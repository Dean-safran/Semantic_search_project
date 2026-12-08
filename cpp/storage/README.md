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

The builder checks model identity, dimensions, counts, numeric values, and ID coverage before returning. It records build duration, post count, and embedding payload bytes in `metrics["storage"]`. Payload bytes count stored floats only. Flat storage, parallel builds, and whole-index memory comparisons are follow-up experiments.
