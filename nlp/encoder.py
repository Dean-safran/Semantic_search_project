"""Generate corpus and query vectors using one pinned MiniLM ONNX model."""
import argparse
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from urllib.request import urlopen
import shutil

import numpy as np
import onnxruntime as ort
from tokenizers import Tokenizer

REVISION = "1110a243fdf4706b3f48f1d95db1a4f5529b4d41"
MODEL = "all-MiniLM-L6-v2"
BASE = f"https://huggingface.co/sentence-transformers/{MODEL}/resolve/{REVISION}"


class Encoder:
    def __init__(self, cache):
        cache = Path(cache)
        cache.mkdir(parents=True, exist_ok=True)
        for remote, local in (("onnx/model.onnx", "model.onnx"), ("tokenizer.json", "tokenizer.json")):
            if not (cache / local).exists():
                with TemporaryDirectory(dir=cache) as tmp:
                    file = Path(tmp) / local
                    with urlopen(f"{BASE}/{remote}", timeout=120) as src, file.open("wb") as dst:
                        shutil.copyfileobj(src, dst)
                    file.replace(cache / local)
        for name, expected in {
            "model.onnx": "6fd5d72fe4589f189f8ebc006442dbb529bb7ce38f8082112682524616046452",
            "tokenizer.json": "be50c3628f2bf5bb5e3a7f17b1f74611b2561a3a27eeab05e5aa30f411572037",
        }.items():
            with (cache / name).open("rb") as file:
                if hashlib.file_digest(file, "sha256").hexdigest() != expected:
                    raise ValueError(f"unexpected {name} in {cache}; use a fresh cache directory")
        self.tokenizer = Tokenizer.from_file(str(cache / "tokenizer.json"))
        self.tokenizer.enable_truncation(max_length=256)
        self.tokenizer.enable_padding()
        options = ort.SessionOptions()
        options.intra_op_num_threads = 2
        self.model = ort.InferenceSession(str(cache / "model.onnx"), options, providers=["CPUExecutionProvider"])

    def encode(self, texts):
        encoded = self.tokenizer.encode_batch(texts)
        inputs = {name: np.asarray([getattr(e, attr) for e in encoded], dtype=np.int64)
                  for name, attr in (("input_ids", "ids"), ("attention_mask", "attention_mask"),
                                     ("token_type_ids", "type_ids"))}
        hidden = self.model.run(None, inputs)[0]
        mask = inputs["attention_mask"][:, :, None]
        pooled = (hidden * mask).sum(axis=1) / mask.sum(axis=1)
        return (pooled / np.maximum(np.linalg.norm(pooled, axis=1, keepdims=True), 1e-12)).astype(np.float32)


def embed_posts(posts_path, model_id, output_path, cache):
    if model_id != MODEL:
        raise ValueError(f"unsupported model {model_id}")
    out = Path(output_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists():
        raise FileExistsError(f"choose a new model output directory: {out}")
    encoder = Encoder(cache)
    digest = hashlib.sha256()
    count = 0
    with TemporaryDirectory(dir=out.parent) as tmp:
        stage = Path(tmp) / "model"
        stage.mkdir()
        with open(posts_path, "rb") as src, (stage / "embeddings.jsonl").open("w") as dst:
            from itertools import islice
            while batch := list(islice(src, 32)):
                digest.update(b"".join(batch))
                rows = [json.loads(line) for line in batch]
                vectors = encoder.encode([row["plain_text"] for row in rows])
                for row, vector in zip(rows, vectors, strict=True):
                    print(json.dumps(dict(post_id=row["id"], embedding=vector.tolist())), file=dst)
                count += len(rows)
        if count == 0:
            raise ValueError("empty corpus")
        metadata = dict(model_name=MODEL, dimension=384, post_count=count, revision=REVISION,
                        posts_sha256=digest.hexdigest())
        (stage / "metadata.json").write_text(json.dumps(metadata))
        stage.rename(out)
    return metadata


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("posts")
    parser.add_argument("output")
    parser.add_argument("--cache", default=".demo/model")
    args = parser.parse_args()
    print(json.dumps(embed_posts(args.posts, MODEL, args.output, args.cache)))
