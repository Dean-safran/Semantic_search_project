#include "search.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <limits>
#include <numeric>
#include <optional>
#include <queue>
#include <sstream>
#include <stdexcept>

namespace semantic {
namespace {
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
double total_weight(const ScoreConfig& config) {
    double total = 0;
    for (const auto& method : config.methods) {
        if (!std::isfinite(method.weight) || method.weight < 0 || method.weight > 1 ||
            (method.comparator == Comparator::cosine && method.model.empty()))
            throw std::invalid_argument("invalid search method or weight");
        total += method.weight;
    }
    if (total == 0) throw std::invalid_argument("at least one positive weight required");
    return total;
}
double raw(const QueryFeatures& query, const Index& index, std::size_t row, const Method& method) {
    if (method.comparator == Comparator::cosine) {
        const auto& q = query.embeddings.at(method.model);
        const auto p = index.get_embedding(method.model, row);
        if (q.empty() || q.size() != p.size()) throw std::invalid_argument("embedding dimension mismatch");
        double dot = 0, qq = 0, pp = 0;
        for (std::size_t i = 0; i < q.size(); ++i) {
            double x = q[i], y = p[i];
            dot += x*y;
            qq += x*x;
            pp += y*y;
        }
        if (!std::isfinite(dot) || !std::isfinite(qq) || !std::isfinite(pp))
            throw std::invalid_argument("nonfinite embedding");
        return qq && pp ? dot / std::sqrt(qq * pp) : 0;
    }
    constexpr double k1 = 1.2, b = 0.75;
    const auto& stats = index.get_corpus_stats();
    if (stats.average_post_length == 0) return 0;
    const double length_factor = k1 * (1-b + b*index.get_doc_length(row)/stats.average_post_length);
    double score = 0;
    for (const auto& term : query.tokens) {
        auto it = stats.document_frequency.find(term);
        if (it == stats.document_frequency.end()) continue;
        const double df = it->second, n = stats.total_num_of_posts;
        if (df > n) throw std::invalid_argument("invalid document frequency");
        const double tf = index.get_term_frequency(row, term);
        score += std::log1p((n-df+0.5)/(df+0.5)) * tf*(k1+1)/(tf+length_factor);
    }
    return score;
}
template<class F> void workers(std::size_t count, F fn) {
    std::vector<std::future<void>> jobs;
    for (std::size_t w = 1; w < count; ++w)
        jobs.push_back(std::async(std::launch::async, fn, w));
    fn(0);
    for (auto& job : jobs) job.get();
}
struct Shard {
    std::size_t begin{}, end{}, cursor{};
    std::vector<std::size_t> rows;
};
}

QueryFeatures prepare_query(const std::string& text, const ScoreConfig& config, const EmbedQuery& embed) {
    total_weight(config);
    QueryFeatures query;
    for (const auto& method : config.methods) {
        if (method.comparator == Comparator::cosine && !query.embeddings.contains(method.model)) {
            if (!embed) throw std::invalid_argument("supply the NLP embedder for cosine queries");
            query.embeddings.emplace(method.model, embed(text, method.model));
        }
    }
    if (std::any_of(config.methods.begin(), config.methods.end(), [](auto& m){return m.comparator == Comparator::bm25;})) {
        std::string word;
        for (unsigned char c : text) {
            if (c >= 'A' && c <= 'Z') word += static_cast<char>(c-'A'+'a');
            else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 128) word += static_cast<char>(c);
            else if (!word.empty()) { query.tokens.push_back(word); word.clear(); }
        }
        if (!word.empty()) query.tokens.push_back(std::move(word));
    }
    return query;
}
QueryFeatures prepare_query(const std::string& text, const ScoreConfig& config) {
    return prepare_query(text, config, {});
}
double score_post(const QueryFeatures& q, const Index& idx, std::size_t row, const ScoreConfig& cfg) {
    if (row >= idx.size()) throw std::out_of_range("post index");
    const double weight = total_weight(cfg);
    double score = 0;
    for (const auto& m : cfg.methods) score += m.weight * raw(q, idx, row, m);
    return score / weight;
}

struct SearchState::Session {
    const Index* index;
    QueryFeatures query;
    ScoreConfig scoring;
    SearchConfig config;
    std::vector<double> scores;
    std::vector<Shard> shards;
    std::optional<std::size_t> last;
    std::size_t remaining;

    bool better(std::size_t a, std::size_t b) const {
        if (scores[a] != scores[b]) return scores[a] > scores[b];
        return index->get_post(a).id < index->get_post(b).id;
    }
    void build(Measurement& record) {
        const auto start = Clock::now();
        const std::size_t n = remaining;
        const auto count = shards.size();
        for (std::size_t w = 0; w < count; ++w) {
            auto& s = shards[w];
            s.begin = w*(n/count) + std::min(w, n%count);
            s.end = s.begin + n/count + (w < n%count);
        }
        const double weight = total_weight(scoring);
        std::vector<double> component(n);
        for (const auto& m : scoring.methods) {
            workers(count, [&](std::size_t w) {
                for (auto i = shards[w].begin; i < shards[w].end; ++i)
                    component[i] = raw(query, *index, i, m);
            });
            if (n == 0) break;
            const auto [lo, hi] = std::minmax_element(component.begin(), component.end());
            const double low = *lo, range = *hi-low;
            for (std::size_t i = 0; i < n; ++i) {
                double value = component[i];
                if (config.normalization_method == Normalization::min_max)
                    value = range == 0 ? 0 : (value-low)/range;
                scores[i] += value * (m.weight / weight);
            }
        }
        record.metrics["scoring_ms"] = elapsed(start);
        workers(count, [&](std::size_t w) {
            if (config.ranking == Ranking::min_heap) return;
            auto& s = shards[w];
            s.rows.resize(s.end-s.begin);
            std::iota(s.rows.begin(), s.rows.end(), s.begin);
            if (config.ranking == Ranking::normal_sort)
                std::sort(s.rows.begin(), s.rows.end(), [&](auto a, auto b){return better(a,b);});
            else
                std::make_heap(s.rows.begin(), s.rows.end(), [&](auto a, auto b){return better(b,a);});
        });
    }

    std::vector<SearchResult> page(std::size_t k, Measurement& record) {
        k = std::min(k, remaining);
        if (k == 0) return {};
        auto best_first = [&](auto a, auto b){return better(a,b);};
        auto worst_first = [&](auto a, auto b){return better(b,a);};
        if (config.ranking == Ranking::min_heap) {
            workers(shards.size(), [&](std::size_t w) {
                auto& s = shards[w];
                s.rows.clear();
                s.cursor = 0;
                for (auto i = s.begin; i < s.end; ++i) {
                    if (last && !better(*last,i)) continue;
                    if (s.rows.size() == k) {
                        if (!better(i,s.rows.front())) continue;
                        std::pop_heap(s.rows.begin(), s.rows.end(), best_first);
                        s.rows.pop_back();
                    }
                    s.rows.push_back(i);
                    std::push_heap(s.rows.begin(), s.rows.end(), best_first);
                }
                std::sort_heap(s.rows.begin(), s.rows.end(), best_first);
            });
        }
        const auto start = Clock::now();
        auto front = [&](std::size_t w) {return shards[w].rows[shards[w].cursor];};
        auto later = [&](auto a, auto b) {return better(front(b), front(a));};
        std::priority_queue<std::size_t,std::vector<std::size_t>,decltype(later)> heads(later);
        for (std::size_t w = 0; w < shards.size(); ++w)
            if (shards[w].cursor < shards[w].rows.size()) heads.push(w);
        std::vector<SearchResult> result;
        result.reserve(k);
        while (result.size() < k) {
            const auto w = heads.top();
            heads.pop();
            auto& s = shards[w];
            const auto row = front(w);
            result.push_back({index->get_post(row), scores[row]});
            last = row;
            if (config.ranking == Ranking::max_heap) {
                std::pop_heap(s.rows.begin(), s.rows.end(), worst_first);
                s.rows.pop_back();
            } else ++s.cursor;
            if (s.cursor < s.rows.size()) heads.push(w);
        }
        remaining -= result.size();
        record.metrics["merge_ms"] = elapsed(start);
        return result;
    }
};
SearchState::SearchState() = default;
SearchState::~SearchState() = default;
SearchState::SearchState(SearchState&&) noexcept = default;
SearchState& SearchState::operator=(SearchState&&) noexcept = default;
void SearchState::reset() { session.reset(); }

std::vector<SearchResult> search(Metrics& metrics, const Index& idx, const QueryFeatures& q,
        const ScoreConfig& scoring, const SearchConfig& cfg, std::size_t k, SearchState& state) {
    const auto start = Clock::now();
    if (!k || !cfg.worker_count) throw std::invalid_argument("page size and worker count must be positive");
    auto& session = state.session;
    bool fresh = !session || session->index != &idx || session->query != q ||
                 session->scoring != scoring || session->config != cfg;
    const auto count = cfg.execution == Execution::parallel ?
        std::clamp(cfg.worker_count, std::size_t{1}, std::max(idx.size(), std::size_t{1})) : 1;
    Measurement record;
    std::ostringstream methods;
    for (const auto& m : scoring.methods)
        methods << (m.comparator == Comparator::bm25 ? "bm25" : "cosine") << '(' << m.model << ',' << m.weight << ") ";
    record.setup = {{"methods", methods.str()}, {"worker_count", std::to_string(count)},
        {"k", std::to_string(k)}, {"execution", cfg.execution == Execution::parallel ? "parallel" : "sequential"},
        {"normalization", cfg.normalization_method == Normalization::min_max ? "min_max" : "none"},
        {"ranking", cfg.ranking == Ranking::min_heap ? "min_heap" : cfg.ranking == Ranking::max_heap ? "max_heap" : "normal_sort"}};
    if (fresh) {
        auto next = std::make_unique<SearchState::Session>(SearchState::Session{
            &idx,q,scoring,cfg,std::vector<double>(idx.size()),std::vector<Shard>(count),{},idx.size()});
        next->build(record);
        session = std::move(next);
    }
    try {
        auto results = session->page(k, record);
        record.metrics[fresh ? "first_page_ms" : "next_page_ms"] = elapsed(start);
        std::size_t bytes = session->scores.capacity()*sizeof(double);
        for (const auto& s : session->shards) bytes += s.rows.capacity()*sizeof(std::size_t);
        record.metrics["cached_score_and_row_bytes"] = static_cast<double>(bytes);
        metrics["search"] = std::move(record);
        return results;
    } catch (...) {
        state.reset();
        throw;
    }
}
}
