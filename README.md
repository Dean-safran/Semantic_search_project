# Semantic_search_project
Semantic search service for noisy online communities. We use NLP to find most relevant posts, and C++ to store, retrieve, and work with posts from backend.  

## Run the local browser demo

From this branch, use a C++20 compiler, CMake 3.16+ and Python 3.12. The first build downloads pinned C++ dependencies. The first embedding run downloads the pinned MiniLM ONNX model and tokenizer. All inference runs on the CPU.

```sh
mkdir -p .demo
cmake -S . -B .demo/build -DCMAKE_BUILD_TYPE=Release
cmake --build .demo/build -j4
ctest --test-dir .demo/build --output-on-failure
python3.12 -m venv .demo/venv
.demo/venv/bin/pip install -r nlp/requirements.txt
python3 scripts/collect.py bsky.app atproto.com --per-handle 100 > .demo/raw.jsonl
.demo/build/clean_posts .demo/raw.jsonl .demo/posts.jsonl 100000
.demo/venv/bin/python nlp/encoder.py .demo/posts.jsonl .demo/embeddings
.demo/venv/bin/python nlp/serve.py .demo/posts.jsonl .demo/embeddings
```

Open [Post search](http://127.0.0.1:8765). Try “custom feed algorithms,” switch between BM25, cosine, and hybrid scoring, choose a ranking structure and worker count, then page through results. Run metrics show the search configuration and latency. Ctrl-C stops the local servers. To reopen the demo with the same corpus, run only the last command.

For Austin’s cleaned JSONL, supply its path directly to the encoder and launcher and choose a fresh embedding output directory. Each row contains string fields `id`, `user_handle`, `plain_text`, `url`, and `timestamp`. IDs must be unique. The launcher checks the corpus hash and model revision before serving. To compare index configurations use `--layout flat|nested` and `--workers 1|2|4|8`.

The Python encoder uses attention-mask mean pooling and L2 normalization. The local C++ server owns the read-only index and up to eight live search sessions. It calls the Python encoder for semantic queries. The API exposes POST /search, POST /next, DELETE /session and GET /metrics. The metrics endpoint returns storage timings and the last 64 search measurements.

With the demo running, verify every page against independent NumPy cosine and BM25 calculations:

```sh
.demo/venv/bin/python scripts/check_demo.py .demo/posts.jsonl .demo/embeddings
```

The December 9 run read 200 raw feed rows from the two handles above, produced 200 unique cleaned posts and 200 aligned 384-dimensional vectors, and matched all results across three scoring modes and three ranking implementations. Public feeds change over time. The local corpus, model files and generated vectors are excluded from Git.
