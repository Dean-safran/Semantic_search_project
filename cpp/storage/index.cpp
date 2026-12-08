#include "index.hpp"
#include "../shared/tokenize.hpp"
#include <nlohmann/json.hpp>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace semantic {
namespace {
using Json = nlohmann::json;
namespace fs = std::filesystem;

std::ifstream open_file(const fs::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot open " + path.string());
    input.exceptions(std::ios::badbit);
    return input;
}

template<class Consume>
void read_lines(const fs::path& path, Consume consume) {
    auto input = open_file(path);
    std::string line;
    std::size_t number = 0;
    while (std::getline(input, line)) {
        ++number;
        try {
            consume(Json::parse(line));
        } catch (const std::exception& error) {
            throw std::runtime_error(path.string() + ":" + std::to_string(number) + ": " + error.what());
        }
    }
}

std::vector<std::vector<float>> load_model(const StoredIndex& index, const std::string& model,
                                            const fs::path& dir, std::size_t& payload_bytes) {
    const auto path = dir / "metadata.json";
    auto input = open_file(path);
    const auto meta = Json::parse(input);
    const auto& dimension = meta.at("dimension");
    if (meta.at("model_name") != model || !dimension.is_number_unsigned() || dimension == 0 ||
        !meta.at("post_count").is_number_unsigned() || meta.at("post_count") != index.size())
        throw std::runtime_error("inconsistent model metadata in " + path.string());
    std::vector<std::vector<float>> vectors(index.size());
    std::size_t loaded = 0;
    read_lines(dir / "embeddings.jsonl", [&](const Json& item) {
        const auto id = item.at(item.contains("post_id") ? "post_id" : "postID").get<std::string>();
        auto& target = vectors.at(index.row_for_id(id));
        if (!target.empty()) throw std::runtime_error("duplicate embedding for " + id);
        const auto& values = item.at(item.contains("embedding") ? "embedding" : "Embedding");
        if (!values.is_array() || dimension != values.size())
            throw std::runtime_error("embedding dimension mismatch for " + id);
        target.reserve(values.size());
        for (const auto& value : values) {
            if (!value.is_number()) throw std::runtime_error("expected numeric embedding component");
            const double x = value.get<double>();
            if (!std::isfinite(x) || std::abs(x) > std::numeric_limits<float>::max())
                throw std::runtime_error("embedding component exceeds float range");
            target.push_back(static_cast<float>(x));
        }
        payload_bytes += target.size() * sizeof(float);
        ++loaded;
    });
    if (loaded != index.size()) throw std::runtime_error("missing embeddings for " + model);
    return vectors;
}
}

std::size_t StoredIndex::get_term_frequency(std::size_t row, const std::string& term) const {
    const auto& counts = frequencies.at(row);
    const auto found = counts.find(term);
    return found == counts.end() ? 0 : found->second;
}

std::span<const float> StoredIndex::get_embedding(const std::string& model, std::size_t row) const {
    return embeddings.at(model).at(row);
}

StoredIndex build_index(Metrics& metrics, const std::filesystem::path& posts_path,
                        const EmbeddingDirs& models, IndexConfig config) {
    const auto start = std::chrono::steady_clock::now();
    if (config.embedding_layout != IndexConfig::Layout::nested ||
        config.build_mode != IndexConfig::Build::sequential)
        throw std::invalid_argument("unsupported index configuration");
    StoredIndex index;
    std::size_t tokens = 0;
    read_lines(posts_path, [&](const Json& row) {
        Post post{row.at("id").get<std::string>(), row.at("user_handle").get<std::string>(),
                  row.at("plain_text").get<std::string>(), row.at("url").get<std::string>(),
                  row.at("timestamp").get<std::string>()};
        if (post.id.empty() || !index.rows.emplace(post.id, index.size()).second)
            throw std::runtime_error("empty or duplicate post ID: " + post.id);
        const auto words = tokenize(post.plain_text);
        auto& counts = index.frequencies.emplace_back();
        for (const auto& word : words)
            if (++counts[word] == 1) ++index.stats.document_frequency[word];
        tokens += words.size();
        index.lengths.push_back(words.size());
        index.posts.push_back(std::move(post));
    });
    index.stats.total_num_of_posts = index.size();
    if (index.size()) index.stats.average_post_length = static_cast<double>(tokens) / index.size();
    std::size_t bytes = 0;
    for (const auto& [model, dir] : models)
        index.embeddings.emplace(model, load_model(index, model, dir, bytes));
    const auto duration = std::chrono::steady_clock::now() - start;
    Measurement record;
    record.setup = {{"build_mode","sequential"},{"embedding_layout","nested"},{"worker_count","1"}};
    record.metrics = {{"build_ms",std::chrono::duration<double,std::milli>(duration).count()},
                      {"posts",static_cast<double>(index.size())},{"embedding_payload_bytes",static_cast<double>(bytes)}};
    metrics["storage"] = std::move(record);
    return index;
}
}
