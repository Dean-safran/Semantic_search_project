# Sequential storage baseline

Build from the repository root with a C++20 compiler and CMake. The build uses an installed nlohmann/json or downloads the pinned 3.11.3 release.

```sh
cmake -S cpp/storage -B build/storage -DCMAKE_BUILD_TYPE=Release
cmake --build build/storage
ctest --test-dir build/storage --output-on-failure
```

Pass the returned index by reference to search. Keep it alive for the duration of the search session.

```cpp
semantic::Metrics metrics;
auto index = semantic::build_index(metrics, "posts.jsonl", {});
```

Austin's cleaned posts file contains one JSON object per line with string fields `id`, `user_handle`, `plain_text`, `url`, and `timestamp`. IDs must be unique. File order determines row order. The index and query use the same tokenizer for BM25.

For semantic search, pass a map of model IDs to directories as the third argument. Each directory contains:

- `metadata.json`, e.g. `{"model_name":"tiny","dimension":2,"post_count":3}`.
- `embeddings.jsonl`, with one record per indexed post, e.g. `{"post_id":"a","embedding":[0.6,0.8]}`. Records may arrive in any order. The loader also accepts the architecture document's field spellings `postID` and `Embedding`.

The builder checks model identity, dimensions, counts, numeric values, and ID coverage. Choose flat storage and four BM25 workers with the fourth argument:

```cpp
semantic::IndexConfig config{semantic::IndexConfig::Layout::flat,
                             semantic::IndexConfig::Build::parallel, 4};
auto index = semantic::build_index(metrics, "posts.jsonl", models, config);
```

Workers count disjoint ranges of posts, then the builder merges the per-worker document frequencies. Both layouts expose the same read-only embedding spans. The storage measurement records build, BM25 statistics and merge times, worker count, layout, post count, and embedding payload bytes.

## Storage experiment

Run `python3 cpp/storage/bench/run.py build/storage/storage_measure` on macOS or Linux. The fixture contains 10,000 posts of 24 tokens and one 32-dimensional embedding per post. Each configuration runs five times in shuffled order in fresh processes. The scan reads all embeddings ten times after construction. Peak RSS includes the entire process and temporary allocations. Results below are medians on arm64 macOS with Apple Clang 17 in Release mode. [Raw samples](bench/results.csv).

| Layout | Workers | Build (ms) | BM25 stats (ms) | Merge (ms) | Scan (ms) | Peak RSS (MiB) |
|---|---:|---:|---:|---:|---:|---:|
| nested | 1 | 94.285 | 28.083 | 0.003 | 0.279 | 23.625 |
| nested | 2 | 80.983 | 14.528 | 0.048 | 0.277 | 23.719 |
| nested | 4 | 73.597 | 7.671 | 0.238 | 0.278 | 24.031 |
| nested | 8 | 72.254 | 6.510 | 0.463 | 0.278 | 24.859 |
| flat | 1 | 93.710 | 27.883 | 0.003 | 0.276 | 23.531 |
| flat | 2 | 80.138 | 14.266 | 0.059 | 0.282 | 23.688 |
| flat | 4 | 74.288 | 7.661 | 0.214 | 0.276 | 24.078 |
| flat | 8 | 72.663 | 6.574 | 0.547 | 0.284 | 24.797 |
