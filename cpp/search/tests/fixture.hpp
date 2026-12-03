#pragma once
#include "search.hpp"
#include <array>
#include <cmath>

// A fixture with a repeated term on even rows. The remaining tokens are filler.
class Fixture final : public semantic::Index {
public:
    explicit Fixture(std::size_t n) : posts(n), embeddings(n) {
        stats.total_num_of_posts = n;
        stats.average_post_length = 4;
        stats.document_frequency["search"] = (n+1)/2;
        for (std::size_t i = 0; i < n; ++i) {
            posts[i].id = std::to_string(n-i);
            posts[i].plain_text = i%2 ? "a b c d" : "search search c d";
            for (std::size_t j = 0; j < embeddings[i].size(); ++j)
                embeddings[i][j] = std::sin((i%997+1)*(j+1)*0.013);
        }
    }
    std::size_t size() const override {return posts.size();}
    const semantic::Post& get_post(std::size_t row) const override {return posts.at(row);}
    std::span<const float> get_embedding(const std::string& model, std::size_t row) const override {
        if (model != "fixture") throw std::invalid_argument("unknown model");
        return embeddings.at(row);
    }
    std::size_t get_term_frequency(std::size_t row, const std::string& term) const override {
        return row%2 == 0 && term == "search" ? 2 : 0;
    }
    std::size_t get_doc_length(std::size_t) const override {return 4;}
    const semantic::CorpusStats& get_corpus_stats() const override {return stats;}
    std::vector<semantic::Post> posts;
    std::vector<std::array<float,32>> embeddings;
    semantic::CorpusStats stats;
};
