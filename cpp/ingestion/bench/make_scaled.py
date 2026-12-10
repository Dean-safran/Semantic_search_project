"""Make a larger raw file for scaling benchmarks by repeating a real one.

Copy k of each row gets a unique post URI (rkey suffix "-k") and a unique text
(" #k" appended), so deduplication keeps it. Use the output for scaling
measurements only, never as a corpus to search.

Usage: python make_scaled.py RAW.jsonl OUT.jsonl ROWS
"""
import json
import sys

def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    source, out_path, target = sys.argv[1], sys.argv[2], int(sys.argv[3])
    with open(source, encoding="utf-8") as f:
        rows = [json.loads(line) for line in f if line.strip()]
    if not rows:
        sys.exit("source has no rows")
    written = 0
    with open(out_path, "w", encoding="utf-8", newline="\n") as out:
        copy = 0
        while written < target:
            for row in rows:
                if written == target:
                    break
                if copy:
                    post = row["post"]
                    row = {"post": {**post, "uri": f'{post["uri"]}-{copy}',
                                    "record": {**post["record"], "text": f'{post["record"]["text"]} #{copy}'}}}
                out.write(json.dumps(row, ensure_ascii=False) + "\n")
                written += 1
            copy += 1
    print(f"wrote {written} rows to {out_path}", file=sys.stderr)

if __name__ == "__main__":
    main()
