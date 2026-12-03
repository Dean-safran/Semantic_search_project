#pragma once

#include "../shared/types.hpp"
#include <functional>
#include <memory>

namespace semantic {
enum class Comparator { cosine, bm25 };
struct Method {
    Comparator comparator;
    std::string model;
    double weight = 1;
    bool operator==(const Method&) const = default;
};
struct ScoreConfig {
    std::vector<Method> methods;
    bool operator==(const ScoreConfig&) const = default;
};
enum class Ranking { normal_sort, min_heap, max_heap };
enum class Execution { sequential, parallel };
enum class Normalization { min_max, none };
struct SearchConfig {
    Execution execution = Execution::sequential;
    Ranking ranking = Ranking::normal_sort;
    std::size_t worker_count = 1;
    Normalization normalization_method = Normalization::min_max;
    bool operator==(const SearchConfig&) const = default;
};
struct QueryFeatures {
    std::vector<std::string> tokens;
    std::unordered_map<std::string, std::vector<float>> embeddings;
    bool operator==(const QueryFeatures&) const = default;
};
using EmbedQuery = std::function<std::vector<float>(const std::string&, const std::string&)>;
QueryFeatures prepare_query(const std::string&, const ScoreConfig&);
QueryFeatures prepare_query(const std::string&, const ScoreConfig&, const EmbedQuery&);

// Raw weighted score for one row. Corpus-wide normalization happens in search().
double score_post(const QueryFeatures&, const Index&, std::size_t, const ScoreConfig&);

class SearchState {
public:
    SearchState();
    ~SearchState();
    SearchState(SearchState&&) noexcept;
    SearchState& operator=(SearchState&&) noexcept;
    void reset();
private:
    struct Session;
    std::unique_ptr<Session> session;
    friend std::vector<SearchResult> search(Metrics&, const Index&, const QueryFeatures&,
        const ScoreConfig&, const SearchConfig&, std::size_t, SearchState&);
};
std::vector<SearchResult> search(Metrics&, const Index&, const QueryFeatures&,
    const ScoreConfig&, const SearchConfig&, std::size_t k, SearchState&);
}
