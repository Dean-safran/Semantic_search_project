#include "index.hpp"
#include "../shared/tokenize.hpp"
#include <nlohmann/json.hpp>
#include <chrono>
#include <algorithm>
#include <future>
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

using Clock = std::chrono::steady_clock;
double elapsed_ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
}

StoredIndex::Embeddings StoredIndex::load_model(const std::string& model, const fs::path& dir,
                                                 IndexConfig::Layout layout, std::size_t& payload_bytes) const {
    const auto path = dir / "metadata.json";
    auto input = open_file(path);
    const auto meta = Json::parse(input);
    const auto& dimension = meta.at("dimension");
    if (meta.at("model_name") != model || !dimension.is_number_unsigned() || dimension == 0 ||
        !meta.at("post_count").is_number_unsigned() || meta.at("post_count") != size())
        throw std::runtime_error("inconsistent model metadata in " + path.string());
    Embeddings vectors;
    vectors.dimension = dimension.get<std::size_t>();
    if (layout == IndexConfig::Layout::flat) {
        if (size() > vectors.flat.max_size() / vectors.dimension)
            throw std::length_error("embedding matrix exceeds maximum size");
        vectors.flat.resize(size() * vectors.dimension);
    } else {
        vectors.nested.resize(size());
    }
    std::vector<bool> seen(size());
    std::size_t loaded = 0;
    read_lines(dir / "embeddings.jsonl", [&](const Json& item) {
        const auto id = item.at(item.contains("post_id") ? "post_id" : "postID").get<std::string>();
        const auto row = row_for_id(id);
        if (seen[row]) throw std::runtime_error("duplicate embedding for " + id);
        const auto& values = item.at(item.contains("embedding") ? "embedding" : "Embedding");
        if (!values.is_array() || dimension != values.size())
            throw std::runtime_error("embedding dimension mismatch for " + id);
        seen[row] = true;
        std::span<float> target;
        if (layout == IndexConfig::Layout::flat) {
            target = std::span(vectors.flat).subspan(row * vectors.dimension, vectors.dimension);
        } else {
            vectors.nested[row].resize(vectors.dimension);
            target = vectors.nested[row];
        }
        auto dest = target.begin();
        for (const auto& value : values) {
            if (!value.is_number()) throw std::runtime_error("expected numeric embedding component");
            const double x = value.get<double>();
            if (!std::isfinite(x) || std::abs(x) > std::numeric_limits<float>::max())
                throw std::runtime_error("embedding component exceeds float range");
            *dest++ = static_cast<float>(x);
        }
        payload_bytes += target.size() * sizeof(float);
        ++loaded;
    });
    if (loaded != size()) throw std::runtime_error("missing embeddings for " + model);
    return vectors;
}

std::size_t StoredIndex::get_term_frequency(std::size_t row, const std::string& term) const {
    const auto& counts = frequencies.at(row);
    const auto found = counts.find(term);
    return found == counts.end() ? 0 : found->second;
}

std::span<const float> StoredIndex::get_embedding(const std::string& model, std::size_t row) const {
    const auto& data = embeddings.at(model);
    if (row >= size()) throw std::out_of_range("embedding row");
    if (data.flat.empty()) return data.nested.at(row);
    return std::span(data.flat).subspan(row * data.dimension, data.dimension);
}

StoredIndex build_index(Metrics& metrics, const std::filesystem::path& posts_path,
                        const EmbeddingDirs& models, IndexConfig config) {
    const auto start = std::chrono::steady_clock::now();
    if ((config.embedding_layout != IndexConfig::Layout::flat && config.embedding_layout != IndexConfig::Layout::nested) ||
        (config.build_mode != IndexConfig::Build::parallel && config.build_mode != IndexConfig::Build::sequential))
        throw std::invalid_argument("unsupported index configuration");
    if (config.worker_count == 0) throw std::invalid_argument("worker_count must be positive");
    StoredIndex index;
    read_lines(posts_path, [&](const Json& row) {
        Post post{row.at("id").get<std::string>(), row.at("user_handle").get<std::string>(),
                  row.at("plain_text").get<std::string>(), row.at("url").get<std::string>(),
                  row.at("timestamp").get<std::string>()};
        if (post.id.empty() || !index.rows.emplace(post.id, index.size()).second)
            throw std::runtime_error("empty or duplicate post ID: " + post.id);
        index.posts.push_back(std::move(post));
    });
    const auto stats_start = Clock::now();
    const auto workers = config.build_mode == IndexConfig::Build::sequential ? 1 :
        std::min(config.worker_count, std::max(std::size_t{1}, index.size()));
    index.frequencies.resize(index.size());
    index.lengths.resize(index.size());
    std::vector<CorpusStats> partial(workers);
    auto count_terms = [&](std::size_t worker) {
        const auto width = index.size() / workers;
        const auto extra = index.size() % workers;
        const auto begin = worker * width + std::min(worker, extra);
        const auto end = begin + width + (worker < extra);
        for (auto row = begin; row < end; ++row) {
            const auto words = tokenize(index.posts[row].plain_text);
            index.lengths[row] = words.size();
            auto& counts = index.frequencies[row];
            for (const auto& word : words)
                if (++counts[word] == 1) ++partial[worker].document_frequency[word];
        }
    };
    std::vector<std::future<void>> jobs;
    for (std::size_t w = 1; w < workers; ++w)
        jobs.emplace_back(std::async(std::launch::async, count_terms, w));
    count_terms(0);
    for (auto& job : jobs) job.get();
    const auto merge_start = Clock::now();
    index.stats.document_frequency = std::move(partial.front().document_frequency);
    for (std::size_t w = 1; w < workers; ++w)
        for (const auto& [term, count] : partial[w].document_frequency)
            index.stats.document_frequency[term] += count;
    std::size_t tokens = 0;
    for (auto length : index.lengths) tokens += length;
    index.stats.total_num_of_posts = index.size();
    if (index.size()) index.stats.average_post_length = static_cast<double>(tokens) / index.size();
    const double merge_ms = elapsed_ms(merge_start);
    const double stats_ms = elapsed_ms(stats_start);
    std::size_t bytes = 0;
    for (const auto& [model, dir] : models)
        index.embeddings.emplace(model, index.load_model(model, dir, config.embedding_layout, bytes));
    const auto duration = std::chrono::steady_clock::now() - start;
    Measurement record;
    record.setup = {{"build_mode", config.build_mode == IndexConfig::Build::parallel ? "parallel" : "sequential"},
                    {"embedding_layout", config.embedding_layout == IndexConfig::Layout::flat ? "flat" : "nested"},
                    {"worker_count", std::to_string(workers)}};
    record.metrics = {{"build_ms",std::chrono::duration<double,std::milli>(duration).count()},
                      {"stats_ms", stats_ms}, {"merge_ms", merge_ms}, {"posts",static_cast<double>(index.size())},{"embedding_payload_bytes",static_cast<double>(bytes)}};
    metrics["storage"] = std::move(record);
    return index;
}
}
