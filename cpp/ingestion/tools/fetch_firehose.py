"""Collect raw English Bluesky posts for the ingestion component.

Phase 1 replays the Jetstream firehose from a fixed cursor and keeps the URIs of
newly created posts whose record has an English language tag (the same rule the
C++ cleaner applies). Phase 2 looks those posts up through the public AppView
(app.bsky.feed.getPosts, 25 URIs per call) to get author handles and to drop
posts that have since been deleted.

Output: one JSON object per line, in Jetstream order:
    {"post": {"uri": ..., "author": {"did": ..., "handle": ...},
              "record": {"$type": ..., "text": ..., "createdAt": ..., "langs": [...]}}}
This is the shape of app.bsky.feed.getAuthorFeed rows (scripts/collect.py),
trimmed to the fields the C++ cleaner reads.

Usage:
    python fetch_firehose.py OUT.jsonl [--target 120000] [--hours-back 6] [--cursor US]

Pass the cursor printed by a previous run to reproduce a collection. A summary
with the cursor, counts and the output's SHA-256 is printed to stderr.
"""
import argparse
import asyncio
import hashlib
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

import websockets

JETSTREAM = "wss://jetstream2.us-east.bsky.network/subscribe"
GET_POSTS = "https://public.api.bsky.app/xrpc/app.bsky.feed.getPosts"
LOOKUP_BATCH = 25
MAX_ATTEMPTS = 6

def is_english(langs):
    if not isinstance(langs, list):
        return False
    for tag in langs:
        if isinstance(tag, str):
            tag = tag.lower()
            if tag == "en" or tag.startswith("en-"):
                return True
    return False

async def collect_uris(cursor, target):
    params = urllib.parse.urlencode({"wantedCollections": "app.bsky.feed.post", "cursor": cursor})
    uris, seen = [], set()
    events = 0
    last_time_us = cursor
    async with websockets.connect(f"{JETSTREAM}?{params}", max_size=2**22) as ws:
        while len(uris) < target:
            event = json.loads(await ws.recv())
            events += 1
            last_time_us = event.get("time_us", last_time_us)
            commit = event.get("commit")
            if event.get("kind") != "commit" or not isinstance(commit, dict):
                continue
            if commit.get("operation") != "create" or commit.get("collection") != "app.bsky.feed.post":
                continue
            record = commit.get("record")
            if not isinstance(record, dict) or not is_english(record.get("langs")):
                continue
            uri = f"at://{event['did']}/app.bsky.feed.post/{commit['rkey']}"
            if uri in seen:
                continue
            seen.add(uri)
            uris.append(uri)
            if len(uris) % 10000 == 0:
                print(f"  collected {len(uris)} URIs", file=sys.stderr)
    return uris, events, last_time_us

def get_posts(batch):
    query = urllib.parse.urlencode([("uris", uri) for uri in batch])
    delay = 1.0
    for attempt in range(1, MAX_ATTEMPTS + 1):
        try:
            with urllib.request.urlopen(f"{GET_POSTS}?{query}", timeout=30) as response:
                return json.load(response)["posts"]
        except urllib.error.HTTPError as error:
            retryable = error.code == 429 or error.code >= 500
            if not retryable or attempt == MAX_ATTEMPTS:
                raise
        except (urllib.error.URLError, TimeoutError):
            if attempt == MAX_ATTEMPTS:
                raise
        time.sleep(delay)
        delay *= 2
    raise RuntimeError("unreachable")

def trim(view):
    author = view.get("author", {})
    record = view.get("record", {})
    return {"post": {
        "uri": view.get("uri"),
        "author": {"did": author.get("did"), "handle": author.get("handle")},
        "record": {key: record[key] for key in ("$type", "text", "createdAt", "langs") if key in record},
    }}

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out")
    parser.add_argument("--target", type=int, default=120_000, help="English post URIs to collect")
    parser.add_argument("--hours-back", type=float, default=6.0, help="replay start, if --cursor is not given")
    parser.add_argument("--cursor", type=int, help="Jetstream cursor (unix microseconds) to start from")
    args = parser.parse_args()
    if args.target <= 0:
        parser.error("--target must be positive")

    cursor = args.cursor if args.cursor is not None else int((time.time() - args.hours_back * 3600) * 1e6)
    started = time.time()
    print(f"phase 1: replaying Jetstream from cursor {cursor}", file=sys.stderr)
    uris, events, end_cursor = asyncio.run(collect_uris(cursor, args.target))
    print(f"  {events} events -> {len(uris)} English post URIs in {time.time() - started:.0f}s", file=sys.stderr)

    print(f"phase 2: looking up {len(uris)} posts", file=sys.stderr)
    tmp = args.out + ".tmp"
    written = misses = 0
    with open(tmp, "w", encoding="utf-8", newline="\n") as out:
        for start in range(0, len(uris), LOOKUP_BATCH):
            batch = uris[start:start + LOOKUP_BATCH]
            found = {view.get("uri"): view for view in get_posts(batch)}
            for uri in batch:
                view = found.get(uri)
                if view is None:
                    misses += 1
                    continue
                out.write(json.dumps(trim(view), ensure_ascii=False) + "\n")
                written += 1
            if (start // LOOKUP_BATCH) % 400 == 0:
                print(f"  {start + len(batch)}/{len(uris)} looked up", file=sys.stderr)
    os.replace(tmp, args.out)

    digest = hashlib.sha256()
    with open(args.out, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            digest.update(chunk)
    print(json.dumps({"out": args.out, "cursor_start": cursor, "cursor_end": end_cursor,
                      "events": events, "uris": len(uris), "rows": written, "lookup_misses": misses,
                      "sha256": digest.hexdigest(), "seconds": round(time.time() - started, 1)}), file=sys.stderr)

if __name__ == "__main__":
    main()
