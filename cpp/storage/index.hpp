#pragma once
#include "../shared/types.hpp"
#include <filesystem>

namespace semantic {

using EmbeddingDirs = std::unordered_map<std::string, std::filesystem::path>;
struct IndexConfig {
    enum class Layout { nested };
    enum class Build { sequential };
    Layout embedding_layout = Layout::nested;
    Build build_mode = Build::sequential;
};

class StoredIndex final : public Index {
public:
    std::size_t size() const override { return posts.size(); }
    const Post& get_post(std::size_t row) const override { return posts.at(row); }
    std::size_t row_for_id(const std::string& id) const { return rows.at(id); }
    std::size_t get_doc_length(std::size_t row) const override { return lengths.at(row); }
    const CorpusStats& get_corpus_stats() const override { return stats; }
    std::size_t get_term_frequency(std::size_t row, const std::string& term) const override;
    std::span<const float> get_embedding(const std::string& model, std::size_t row) const override;

private:
    std::vector<Post> posts;
    std::unordered_map<std::string, std::size_t> rows;
    std::vector<std::unordered_map<std::string, std::size_t>> frequencies;
    std::vector<std::size_t> lengths;
    CorpusStats stats;
    std::unordered_map<std::string, std::vector<std::vector<float>>> embeddings;

    friend StoredIndex build_index(Metrics&, const std::filesystem::path&, const EmbeddingDirs&, IndexConfig);
};

StoredIndex build_index(Metrics&, const std::filesystem::path& posts_path,
                        const EmbeddingDirs& models, IndexConfig config = {});
}
