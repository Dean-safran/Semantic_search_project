# Search and ranking

Build from the repository root with CMake or a C++20 compiler.

```sh
cmake -S cpp/search -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
./build/search_bench
```

The equivalent direct build used on macOS is

```sh
c++ -std=c++20 -O2 -pthread -Icpp/search cpp/search/search.cpp cpp/search/tests/search_test.cpp -o /tmp/search_test
/tmp/search_test
c++ -std=c++20 -O2 -pthread -Icpp/search cpp/search/search.cpp cpp/search/bench/search_bench.cpp -o /tmp/search_bench
/tmp/search_bench
```

## Integration

The read-only Index contract in cpp/shared/types.hpp follows the roadmap. Storage should implement these accessors and provide unique post IDs. Document length and average document length count tokens. Index objects must remain alive and immutable during a session. Reset before rebuilding an index in place. Each client session owns a SearchState. Serialize calls on that state.

For lexical queries, call prepare_query(text, score_config). Its tokenizer lowercases ASCII and splits at ASCII punctuation and whitespace, preserving non-ASCII bytes. The index builder should use matching tokenization. For cosine or hybrid search, pass the Python bridge as the third argument to prepare_query, or construct QueryFeatures from its tokens and model-keyed vectors. The callback receives plaintext and model ID once per selected model.

```cpp
semantic::ScoreConfig score{{{semantic::Comparator::bm25, "", 1.0}}};
auto query = semantic::prepare_query("internship", score);
semantic::Metrics metrics;
semantic::SearchState state;
semantic::SearchConfig config;
auto first = semantic::search(metrics, index, query, score, config, 25, state);
auto next = semantic::search(metrics, index, query, score, config, 25, state);
```

score_post returns the raw weighted average for one post. search computes each component once per post, min-max normalizes across the entire corpus, then takes the weighted mean. A constant component or a zero-norm cosine vector contributes zero after normalization or in raw cosine, respectively. BM25 uses k1 = 1.2, b = 0.75, and positive log-smoothed IDF. Repeated query tokens contribute repeatedly. Set normalization_method to none for raw weighted scores.

The parallel execution mode assigns disjoint ranges to workers using C++ futures. Each worker builds its own sorted run or heap. A heap of shard heads merges pages in descending score order with lexicographic post ID as the tie-breaker. Bounded min-heaps scan cached scores past the previous page boundary to select another page. Exhaustion returns an empty vector. Changing query features, configurations, or index identity restarts pagination. Changing page size alone continues it. Each call replaces metrics["search"]; the caller can append this measurement to its history.

## Scaling experiment

[Raw measurements](bench/results.csv) cover 1K, 10K, and 100K synthetic posts, five runs per configuration, on arm64 macOS with Apple Clang 17 and -O2. Each run uses the same 32-dimensional fixture, 70% cosine and 30% BM25, with 25 results per page. Index setup and query embedding are outside the timer.

Median results at 100K posts:

| Ranking | Workers | First page (ms) | Second page (ms) | Cached score and row bytes |
| --- | ---: | ---: | ---: | ---: |
| Full sort | 1 | 17.231 | 0.004 | 1,600,000 |
| Full sort | 8 | 3.221 | 0.005 | 1,600,000 |
| Min-heap | 1 | 4.729 | 0.155 | 800,256 |
| Min-heap | 8 | 1.626 | 0.117 | 802,048 |
| Max-heap | 1 | 5.304 | 0.007 | 1,600,000 |
| Max-heap | 8 | 1.621 | 0.008 | 1,600,000 |

Eight workers brought the max-heap first page from 5.30 ms to 1.62 ms. At eight workers both heaps delivered the first page in about 1.6 ms. The min-heap used about half the cache space, while the max-heap returned the second page about 15 times faster. The byte count measures allocated vector capacity for cached scores and row indices. Total process memory also includes the index, temporary score buffers, thread stacks, strings and allocator overhead. Real post lengths and model dimensions may change the tradeoff.
