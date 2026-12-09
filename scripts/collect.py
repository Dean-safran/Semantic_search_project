"""Write public Bluesky author-feed rows to stdout, one JSON object per line."""
import argparse
import json
from urllib.parse import urlencode
from urllib.request import urlopen

parser = argparse.ArgumentParser()
parser.add_argument("handles", nargs="+")
parser.add_argument("--per-handle", type=int, default=100)
args = parser.parse_args()
for handle in args.handles:
    cursor = None
    remaining = args.per_handle
    while remaining > 0:
        params = dict(actor=handle, limit=min(100, remaining))
        if cursor:
            params["cursor"] = cursor
        url = "https://public.api.bsky.app/xrpc/app.bsky.feed.getAuthorFeed?" + urlencode(params)
        with urlopen(url, timeout=30) as response:
            page = json.load(response)
        for row in page["feed"]:
            print(json.dumps(row, ensure_ascii=False))
        remaining -= len(page["feed"])
        next_cursor = page.get("cursor")
        if not page["feed"] or not next_cursor or next_cursor == cursor:
            break
        cursor = next_cursor
