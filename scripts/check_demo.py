"""Verify a running local demo against an independent reference ranking."""
import argparse
from collections import Counter
import json
import math
from pathlib import Path
import re
import sys
from urllib.request import Request, urlopen
from urllib.error import HTTPError
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "nlp"))
from encoder import Encoder

parser = argparse.ArgumentParser()
parser.add_argument("posts", type=Path)
parser.add_argument("embeddings", type=Path)
parser.add_argument("--cache", default=".demo/model")
parser.add_argument("--port", type=int, default=8765)
args = parser.parse_args()


def call(path, method="GET", **body):
    payload = json.dumps(body).encode() if method != "GET" else None
    req = Request(f"http://127.0.0.1:{args.port}/{path}", data=payload, method=method,
                  headers={"Content-Type": "application/json"})
    with urlopen(req, timeout=60) as response:
        return json.load(response)


def tokenize(text):
    return re.findall(r"[a-z0-9\x80-\U0010ffff]+", text.translate(str.maketrans(
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz")))


def normalized(scores):
    spread = np.ptp(scores)
    return (scores - scores.min()) / spread if spread else np.zeros_like(scores)


posts = [json.loads(line) for line in args.posts.open()]
ids = [p["id"] for p in posts]
vectors = {p["post_id"]: p["embedding"] for p in map(json.loads, (args.embeddings / "embeddings.jsonl").open())}
matrix = np.asarray([vectors[i] for i in ids], dtype=np.float64)
query = "custom feed algorithms"
q = Encoder(args.cache).encode([query])[0].astype(np.float64)
cosine = (matrix @ q) / (np.linalg.norm(matrix, axis=1) * np.linalg.norm(q))
counts = [Counter(tokenize(p["plain_text"])) for p in posts]
lengths = np.asarray([sum(c.values()) for c in counts])
lexical = np.zeros(len(ids))
for word in tokenize(query):
    tf = np.asarray([c[word] for c in counts])
    df = np.count_nonzero(tf)
    lexical += math.log1p((len(ids)-df+0.5)/(df+0.5)) * tf*2.2/(tf+1.2*(0.25+0.75*lengths/lengths.mean()))
for weight in (0, 0.7, 1):
    expected = weight * normalized(cosine) + (1-weight)*normalized(lexical)
    order = sorted(range(len(ids)), key=lambda i: (-expected[i], ids[i]))
    for ranking in ("sort", "min_heap", "max_heap"):
        page = call("search", "POST", query=query, semantic_weight=weight, k=13, workers=4, ranking=ranking)
        session = page["session"]
        rows = page["results"]
        while page["remaining"]:
            page = call("next", "POST", session=session)
            assert "scoring_ms" not in page["measurement"]["metrics"]
            rows.extend(page["results"])
        assert [r["id"] for r in rows] == [ids[i] for i in order], (weight, ranking)
        np.testing.assert_allclose([r["score"] for r in rows], expected[order], atol=1e-6)
        assert call("next","POST",session=session)["results"] == []
        call("session","DELETE",session=session)
        try:
            call("next","POST",session=session)
        except HTTPError as error:
            assert error.code == 400
        else:
            raise AssertionError("deleted session still served results")
assert call("metrics")["storage"]["metrics"]["posts"] == len(posts)
print(f"Verified all {len(ids)} posts for 9 scoring/ranking combinations, pagination, reset and metrics.")
