"""Run the local query encoder and the browser-facing C++ demo together."""
import argparse
import hashlib
import json
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
import subprocess
import threading
from encoder import Encoder, MODEL, REVISION


def serve(args):
    root = Path(__file__).resolve().parents[1]
    metadata = json.loads((args.embeddings / "metadata.json").read_text())
    if metadata["model_name"] != MODEL or metadata["revision"] != REVISION:
        raise ValueError("query and corpus encoder revisions differ")
    with args.posts.open("rb") as file:
        if hashlib.file_digest(file, "sha256").hexdigest() != metadata["posts_sha256"]:
            raise ValueError("posts have changed since embedding; regenerate the embeddings")
    encoder = Encoder(args.cache)

    class Handler(BaseHTTPRequestHandler):
        def do_POST(self):
            if self.path != "/embed":
                return self.send_error(404)
            size = int(self.headers.get("Content-Length", 0))
            if not 0 < size <= 32768:
                return self.send_error(400)
            try:
                text = json.loads(self.rfile.read(size))["text"]
                payload = json.dumps(encoder.encode([text])[0].tolist()).encode()
            except (ValueError, KeyError, TypeError):
                return self.send_error(400)
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)

        def log_message(self, *args):
            pass

    with HTTPServer(("127.0.0.1", 0), Handler) as bridge:
        threading.Thread(target=bridge.serve_forever, daemon=True).start()
        command = [str(args.server), str(args.posts), str(args.embeddings),
                   str(bridge.server_port), str(root / "ui"), str(args.port), args.layout, str(args.workers)]
        with subprocess.Popen(command) as process:
            try:
                return process.wait()
            finally:
                process.terminate()
                bridge.shutdown()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("posts", type=Path)
    parser.add_argument("embeddings", type=Path)
    parser.add_argument("--server", type=Path, default=Path(".demo/build/search_server"))
    parser.add_argument("--cache", default=".demo/model")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--layout", choices=["flat", "nested"], default="flat")
    parser.add_argument("--workers", type=int, choices=range(1, 9), default=4)
    try:
        raise SystemExit(serve(parser.parse_args()))
    except KeyboardInterrupt:
        pass
