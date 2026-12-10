#include "ingestion.hpp"

#include "detail/concurrency.hpp"
#include "detail/modes.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <variant>

namespace semantic {
namespace ingestion::detail {
namespace {
using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

std::string_view mode_name(IngestConfig::Mode mode) {
    switch (mode) {
        case IngestConfig::Mode::sequential: return "sequential";
        case IngestConfig::Mode::parallel: return "parallel";
        case IngestConfig::Mode::bounded_queue: return "bounded_queue";
    }
    throw std::invalid_argument("unknown ingestion mode");
}

void require_positive(std::size_t value, const char* field) {
    if (value == 0) throw std::invalid_argument(std::string("IngestConfig::") + field + " must be at least 1");
}

void validate(const IngestConfig& config) {
    switch (config.mode) {
        case IngestConfig::Mode::sequential: return;
        case IngestConfig::Mode::bounded_queue: require_positive(config.queue_capacity, "queue_capacity"); [[fallthrough]];
        case IngestConfig::Mode::parallel:
            require_positive(config.worker_count, "worker_count");
            require_positive(config.batch_size, "batch_size");
            return;
    }
    throw std::invalid_argument("unknown ingestion mode");
}

Measurement make_measurement(const std::filesystem::path& source, std::size_t limit, const IngestConfig& config,
                             const RunStats& stats, const OrderedCollector& collector, double time_ms) {
    Measurement m;
    m.setup["execution"] = std::string(mode_name(config.mode));
    m.setup["limit"] = std::to_string(limit);
    m.setup["source"] = source.string();
    if (config.mode != IngestConfig::Mode::sequential) {
        m.setup["worker_count"] = std::to_string(config.worker_count);
        m.setup["batch_size"] = std::to_string(config.batch_size);
    }
    if (config.mode == IngestConfig::Mode::bounded_queue)
        m.setup["queue_capacity"] = std::to_string(config.queue_capacity);

    const auto& d = stats.drops;
    const auto count = [](std::size_t n) { return static_cast<double>(n); };
    const std::size_t rejected = d[DropReason::malformed] + d[DropReason::not_post] + d[DropReason::non_english] +
                                 d[DropReason::invalid_text] + d[DropReason::invalid_timestamp];
    auto& out = m.metrics;
    out["rows_read"] = count(stats.rows_read);
    out["posts"] = count(collector.size());
    out["rejected"] = count(rejected);
    out["duplicates"] = count(collector.duplicate_ids() + collector.duplicate_texts());
    out["time_ms"] = time_ms;
    out["posts_per_second"] = time_ms > 0 ? count(collector.size()) * 1000.0 / time_ms : 0.0;
    out["blank"] = count(d[DropReason::blank]);
    out["malformed"] = count(d[DropReason::malformed]);
    out["not_post"] = count(d[DropReason::not_post]);
    out["non_english"] = count(d[DropReason::non_english]);
    out["invalid_text"] = count(d[DropReason::invalid_text]);
    out["invalid_timestamp"] = count(d[DropReason::invalid_timestamp]);
    out["duplicate_id"] = count(collector.duplicate_ids());
    out["duplicate_text"] = count(collector.duplicate_texts());
    if (config.mode == IngestConfig::Mode::bounded_queue) {
        out["reader_window_wait_ms"] = stats.reader_window_wait_ms;
        out["reader_queue_wait_ms"] = stats.reader_queue_wait_ms;
        out["worker_idle_ms"] = stats.worker_idle_ms;
        out["max_queue_depth"] = count(stats.max_queue_depth);
        out["reorder_high_water"] = count(stats.reorder_high_water);
    } else {
        out["read_ms"] = stats.read_ms;
        out["process_ms"] = stats.process_ms;
        if (config.mode == IngestConfig::Mode::parallel) out["merge_ms"] = stats.merge_ms;
    }
    return m;
}
}

std::string read_file(const std::filesystem::path& source) {
    std::ifstream in(source, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + source.string());
    std::error_code ec;
    const auto size = std::filesystem::file_size(source, ec);
    if (ec) throw std::runtime_error("cannot read size of " + source.string() + ": " + ec.message());
    std::string data(static_cast<std::size_t>(size), '\0');
    in.read(data.data(), static_cast<std::streamsize>(data.size()));
    if (static_cast<std::uintmax_t>(in.gcount()) != size) throw std::runtime_error("cannot read " + source.string());
    return data;
}

std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> lines;
    lines.reserve(static_cast<std::size_t>(std::count(text.begin(), text.end(), '\n')) + 1);
    std::size_t start = 0;
    while (start < text.size()) {
        const auto newline = text.find('\n', start);
        if (newline == std::string_view::npos) {
            lines.push_back(text.substr(start));
            break;
        }
        lines.push_back(text.substr(start, newline - start));
        start = newline + 1;
    }
    return lines;
}

void run_sequential(const std::filesystem::path& source, LineStep step, OrderedCollector& collector,
                    RunStats& stats) {
    const auto read_start = Clock::now();
    const std::string data = read_file(source);
    const auto lines = split_lines(strip_bom(data));
    stats.read_ms = ms_since(read_start);

    const auto process_start = Clock::now();
    collector.reserve(lines.size());
    for (const auto line : lines) {
        if (collector.full()) break;
        ++stats.rows_read;
        auto result = step(line);
        if (auto* post = std::get_if<Post>(&result))
            collector.offer(std::move(*post));
        else
            stats.drops.add(std::get<DropReason>(result));
    }
    stats.process_ms = ms_since(process_start);
}

void run_parallel(const std::filesystem::path& source, const IngestConfig& config, LineStep step,
                  OrderedCollector& collector, RunStats& stats) {
    const auto read_start = Clock::now();
    const std::string data = read_file(source);
    const auto lines = split_lines(strip_bom(data));
    stats.read_ms = ms_since(read_start);

    const auto process_start = Clock::now();
    const std::size_t batch_size = config.batch_size;
    const std::size_t batch_count = lines.size() / batch_size + (lines.size() % batch_size != 0);
    const std::size_t thread_count = std::min(config.worker_count, batch_count);
    std::vector<std::vector<Post>> results(batch_count);
    std::vector<DropCounts> worker_drops(thread_count);
    std::atomic<std::size_t> next_batch{0};
    std::atomic<bool> stop{false};
    FirstError error;
    {
        auto work = [&](std::size_t worker) {
            DropCounts drops;
            try {
                while (!stop.load(std::memory_order_relaxed)) {
                    const std::size_t batch = next_batch.fetch_add(1, std::memory_order_relaxed);
                    if (batch >= batch_count) break;
                    const std::size_t first = batch * batch_size;
                    const std::size_t last = first + std::min(batch_size, lines.size() - first);
                    auto& posts = results[batch];
                    posts.reserve(last - first);
                    for (std::size_t i = first; i < last; ++i) {
                        auto result = step(lines[i]);
                        if (auto* post = std::get_if<Post>(&result))
                            posts.push_back(std::move(*post));
                        else
                            drops.add(std::get<DropReason>(result));
                    }
                }
            } catch (...) {
                stop.store(true, std::memory_order_relaxed);
                error.capture();
            }
            worker_drops[worker] = drops;
        };
        std::vector<std::jthread> threads;
        threads.reserve(thread_count);
        for (std::size_t worker = 0; worker < thread_count; ++worker) threads.emplace_back(work, worker);
    }
    error.rethrow_if_set();
    stats.process_ms = ms_since(process_start);

    const auto merge_start = Clock::now();
    stats.rows_read = lines.size();
    for (const auto& drops : worker_drops) stats.drops += drops;
    std::size_t valid = 0;
    for (const auto& batch : results) valid += batch.size();
    collector.reserve(valid);
    for (auto& batch : results) {
        for (auto& post : batch) {
            if (collector.full()) break;
            collector.offer(std::move(post));
        }
        if (collector.full()) break;
    }
    stats.merge_ms = ms_since(merge_start);
}

std::vector<Post> load_with_step(Metrics& metrics, const std::filesystem::path& source, std::size_t limit,
                                 const IngestConfig& config, LineStep step) {
    validate(config);
    const auto start = Clock::now();
    OrderedCollector collector(limit);
    RunStats stats;
    switch (config.mode) {
        case IngestConfig::Mode::sequential: run_sequential(source, step, collector, stats); break;
        case IngestConfig::Mode::parallel: run_parallel(source, config, step, collector, stats); break;
        case IngestConfig::Mode::bounded_queue: run_bounded_queue(source, config, step, collector, stats); break;
    }
    const double time_ms = ms_since(start);
    auto measurement = make_measurement(source, limit, config, stats, collector, time_ms);
    auto posts = collector.take();
    metrics["ingestion"] = std::move(measurement);
    return posts;
}
}

std::vector<Post> load_and_clean_posts(Metrics& metrics, const std::filesystem::path& source, std::size_t limit,
                                       const IngestConfig& config) {
    return ingestion::detail::load_with_step(metrics, source, limit, config, &ingestion::detail::process_line);
}

void save_posts(const std::vector<Post>& posts, const std::filesystem::path& output) {
    namespace fs = std::filesystem;
    if (output.has_parent_path()) fs::create_directories(output.parent_path());
    fs::path temporary = output;
    temporary += ".tmp";
    bool committed = false;
    const ingestion::detail::ScopeExit remove_temporary([&] {
        if (committed) return;
        std::error_code ignored;
        fs::remove(temporary, ignored);
    });
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("cannot create " + temporary.string());
        nlohmann::ordered_json row = nlohmann::ordered_json::object();
        for (const auto& post : posts) {
            row["id"] = post.id;
            row["user_handle"] = post.user_handle;
            row["plain_text"] = post.plain_text;
            row["url"] = post.url;
            row["timestamp"] = post.timestamp;
            out << row.dump() << '\n';
        }
        out.close();
        if (!out) throw std::runtime_error("cannot write " + temporary.string());
    }
    fs::rename(temporary, output);
    committed = true;
}
}
