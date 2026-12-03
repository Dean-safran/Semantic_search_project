#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace semantic {
struct Post {
    std::string id, user_handle, plain_text, url, timestamp;
};

struct CorpusStats {
    std::size_t total_num_of_posts{};
    double average_post_length{};
    std::unordered_map<std::string, std::size_t> document_frequency;
};

// Storage owns the backing data. Spans and post references remain valid
// throughout a search session, including concurrent read-only access.
struct Index {
    virtual ~Index() = default;
    virtual std::size_t size() const = 0;
    virtual const Post& get_post(std::size_t row) const = 0;
    virtual std::span<const float> get_embedding(const std::string& model, std::size_t row) const = 0;
    virtual std::size_t get_term_frequency(std::size_t row, const std::string& term) const = 0;
    virtual std::size_t get_doc_length(std::size_t row) const = 0;
    virtual const CorpusStats& get_corpus_stats() const = 0;
};

struct Measurement {
    std::unordered_map<std::string, std::string> setup;
    std::unordered_map<std::string, double> metrics;
};
using Metrics = std::unordered_map<std::string, Measurement>;

struct SearchResult {
    Post post;
    double score;
};
}
