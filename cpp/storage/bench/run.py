"""Usage: python3 run.py /path/to/storage_measure > results.csv"""
import itertools
import json
import random
import subprocess
import sys
import tempfile
from pathlib import Path

rows, dims = 10_000, 32
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    rng = random.Random(42)
    with (root / "posts.jsonl").open("w") as posts, (root / "embeddings.jsonl").open("w") as vectors:
        for row in range(rows):
            words = [f"word{rng.randrange(2048)}" for _ in range(24)]
            print(json.dumps(dict(id=str(row), user_handle="u", plain_text=" ".join(words),
                                  timestamp="", url="")), file=posts)
            print(json.dumps(dict(post_id=str(rows-1-row),
                                  embedding=[rng.randrange(-32, 33) for _ in range(dims)])), file=vectors)
    (root / "metadata.json").write_text(json.dumps(dict(model_name="fixture", dimension=dims, post_count=rows)))
    runs = list(itertools.product(range(1, 6), ("nested", "flat"), (1, 2, 4, 8)))
    rng.shuffle(runs)
    print("repeat,layout,workers,build_ms,stats_ms,merge_ms,scan_ms,peak_rss_mib,checksum")
    for repeat, layout, workers in runs:
        sample = subprocess.check_output([sys.argv[1], tmp, layout, str(workers)], text=True).strip()
        print(repeat, layout, workers, sample, sep=",")
