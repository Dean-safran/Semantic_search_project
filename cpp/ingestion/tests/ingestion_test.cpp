#include "check.hpp"
#include "detail/modes.hpp"
#include "fixture.hpp"
#include "ingestion.hpp"

#include <atomic>
#include <chrono>
#include <limits>
#include <string>
#include <thread>

using namespace ingestion_test;
using semantic::IngestConfig;
using semantic::Measurement;
using semantic::Metrics;
using Mode = IngestConfig::Mode;
namespace detail = semantic::ingestion::detail;

namespace {
constexpr std::size_t no_limit = std::numeric_limits<std::size_t>::max();

struct Outcome {
    std::string bytes;
    Measurement measurement;
};

Outcome run_mode(const fs::path& source, const fs::path& output, std::size_t limit, const IngestConfig& config,
                 detail::LineStep step = &detail::process_line) {
    Metrics metrics;
    const auto posts = detail::load_with_step(metrics, source, limit, config, step);
    semantic::save_posts(posts, output);
    return {file_bytes(output), metrics.at("ingestion")};
}

std::string describe(const IngestConfig& c, std::size_t limit) {
    const char* mode = c.mode == Mode::sequential ? "sequential" : c.mode == Mode::parallel ? "parallel" : "bounded_queue";
    return std::string(mode) + " workers=" + std::to_string(c.worker_count) + " batch=" + std::to_string(c.batch_size) +
           " queue=" + std::to_string(c.queue_capacity) + " limit=" + std::to_string(limit);
}

std::vector<IngestConfig> concurrent_configs() {
    std::vector<IngestConfig> configs;
    constexpr std::size_t worker_counts[] = {1, 2, 3, 8};
    constexpr std::size_t batch_sizes[] = {1, 7, 1024};
    constexpr std::size_t queue_capacities[] = {1, 4};
    for (const std::size_t workers : worker_counts)
        for (const std::size_t batch : batch_sizes) {
            configs.push_back({Mode::parallel, workers, batch, 1});
            for (const std::size_t queue : queue_capacities) configs.push_back({Mode::bounded_queue, workers, batch, queue});
        }
    return configs;
}

const std::vector<std::string> counter_keys = {"rows_read", "posts", "rejected", "duplicates", "blank",
                                               "malformed", "not_post", "non_english", "invalid_text",
                                               "invalid_timestamp", "duplicate_id", "duplicate_text"};

void equivalence() {
    TempDir dir;
    const auto source = dir.path / "raw.jsonl";
    write_file(source, make_corpus(42, 3000).bytes);

    const auto all = run_mode(source, dir.path / "golden.jsonl", no_limit, {});
    const auto& g = all.measurement.metrics;
    for (const char* key : {"posts", "blank", "malformed", "not_post", "non_english", "invalid_text",
                            "invalid_timestamp", "duplicate_id", "duplicate_text"})
        check(g.at(key) > 0, std::string("fixture exercises ") + key);
    check(g.at("rows_read") == 3000, "every line read");

    const auto half = static_cast<std::size_t>(g.at("posts")) / 2;
    for (std::size_t limit : {std::size_t{0}, std::size_t{1}, half, no_limit}) {
        const auto golden = run_mode(source, dir.path / "golden.jsonl", limit, {});
        for (const auto& config : concurrent_configs()) {
            const auto outcome = run_mode(source, dir.path / "out.jsonl", limit, config);
            const auto what = describe(config, limit);
            check(outcome.bytes == golden.bytes, "same bytes as sequential: " + what);
            check(outcome.measurement.metrics.at("posts") == golden.measurement.metrics.at("posts"), "posts: " + what);
            if (limit == no_limit)
                for (const auto& key : counter_keys)
                    check(outcome.measurement.metrics.at(key) == golden.measurement.metrics.at(key),
                          key + ": " + what);
        }
    }
}

void edge_cases() {
    TempDir dir;
    const auto source = dir.path / "raw.jsonl";
    std::vector<IngestConfig> configs = concurrent_configs();
    configs.push_back({});
    const auto expect_all = [&](const std::string& bytes, double posts, const std::string& what) {
        write_file(source, bytes);
        const auto golden = run_mode(source, dir.path / "golden.jsonl", no_limit, {});
        check(golden.measurement.metrics.at("posts") == posts, what + ": post count");
        for (const auto& config : configs)
            check(run_mode(source, dir.path / "out.jsonl", no_limit, config).bytes == golden.bytes,
                  what + ": " + describe(config, no_limit));
    };
    expect_all("", 0, "empty file");
    expect_all("\xEF\xBB\xBF", 0, "BOM only");
    expect_all("{x\n{y\n\n", 0, "all invalid");
    expect_all(raw_row(RawPost{}), 1, "one line without a newline");
    expect_all("\xEF\xBB\xBF" + raw_row(RawPost{}) + "\r\n", 1, "BOM and CRLF on the first line");
}

void errors() {
    TempDir dir;
    const auto missing = dir.path / "missing.jsonl";
    Metrics metrics;
    metrics["ingestion"].setup["marker"] = "untouched";
    for (const auto& config : {IngestConfig{}, IngestConfig{Mode::parallel, 2, 4, 1}, IngestConfig{Mode::bounded_queue, 2, 4, 2}})
        check_throws<std::runtime_error>([&] { semantic::load_and_clean_posts(metrics, missing, 10, config); },
                                         "missing source: " + describe(config, 10));
    check(metrics.at("ingestion").setup.at("marker") == "untouched", "metrics not written on failure");

    const auto source = dir.path / "raw.jsonl";
    write_file(source, raw_row(RawPost{}));
    for (const auto& config : {IngestConfig{Mode::parallel, 0, 4, 1}, IngestConfig{Mode::parallel, 2, 0, 1},
                               IngestConfig{Mode::bounded_queue, 0, 4, 1}, IngestConfig{Mode::bounded_queue, 2, 0, 1},
                               IngestConfig{Mode::bounded_queue, 2, 4, 0},
                               IngestConfig{static_cast<Mode>(99), 1, 1, 1}})
        check_throws<std::invalid_argument>([&] { semantic::load_and_clean_posts(metrics, source, 10, config); },
                                            "invalid config: " + describe(config, 10));

    semantic::load_and_clean_posts(metrics, source, 10, {Mode::sequential, 0, 0, 0});
    const auto& setup = metrics.at("ingestion").setup;
    check(setup.at("execution") == "sequential" && !setup.contains("worker_count") && !setup.contains("queue_capacity"),
          "sequential setup omits unused fields");
    semantic::load_and_clean_posts(metrics, source, 10, {Mode::parallel, 2, 4, 0});
    check(metrics.at("ingestion").setup.contains("batch_size") && !metrics.at("ingestion").setup.contains("queue_capacity"),
          "parallel ignores queue_capacity");
    semantic::load_and_clean_posts(metrics, source, 10, {Mode::bounded_queue, 2, 4, 3});
    const auto& bq = metrics.at("ingestion");
    check(bq.setup.at("queue_capacity") == "3" && bq.metrics.contains("reorder_high_water") &&
              !bq.metrics.contains("read_ms"),
          "bounded_queue setup and metrics");
}

std::atomic<std::size_t> step_calls{0};
std::size_t throw_at = 0;
std::string slow_line;

detail::LineResult throw_on_kth(std::string_view line) {
    if (step_calls.fetch_add(1) == throw_at) throw std::runtime_error("injected failure");
    return detail::process_line(line);
}

detail::LineResult slow_on_one_line(std::string_view line) {
    if (line == slow_line) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    return detail::process_line(line);
}

void worker_failure_propagates() {
    TempDir dir;
    const auto source = dir.path / "raw.jsonl";
    write_file(source, make_corpus(7, 2000).bytes);
    std::vector<IngestConfig> configs = concurrent_configs();
    configs.push_back({});
    for (std::size_t at : {std::size_t{0}, std::size_t{999}, std::size_t{1999}}) {
        throw_at = at;
        for (const auto& config : configs) {
            step_calls = 0;
            Metrics metrics;
            bool rethrown = false;
            try {
                detail::load_with_step(metrics, source, no_limit, config, &throw_on_kth);
            } catch (const std::runtime_error& e) {
                rethrown = std::string(e.what()) == "injected failure";
            }
            check(rethrown, "original exception rethrown, no hang: line " + std::to_string(at) + " " +
                                describe(config, no_limit));
            check(!metrics.contains("ingestion"), "no metrics after a failure");
        }
    }
}

void reorder_buffer_is_bounded() {
    TempDir dir;
    const auto source = dir.path / "raw.jsonl";
    const auto corpus = make_corpus(11, 2000);
    write_file(source, corpus.bytes);
    slow_line = std::string(detail::strip_bom(detail::split_lines(corpus.bytes).front()));
    const auto golden = run_mode(source, dir.path / "golden.jsonl", no_limit, {});
    for (const IngestConfig config : {IngestConfig{Mode::bounded_queue, 4, 1, 2}, IngestConfig{Mode::bounded_queue, 8, 3, 1}}) {
        const auto outcome = run_mode(source, dir.path / "out.jsonl", no_limit, config, &slow_on_one_line);
        const auto high_water = outcome.measurement.metrics.at("reorder_high_water");
        check(high_water <= static_cast<double>(config.queue_capacity + config.worker_count),
              "reorder buffer bounded: high water " + std::to_string(high_water) + " " + describe(config, no_limit));
        check(outcome.bytes == golden.bytes, "output unchanged by a slow worker");
        check(outcome.measurement.metrics.at("max_queue_depth") <= static_cast<double>(config.queue_capacity),
              "input queue within capacity");
    }
}
}

int main() {
    return run({{"equivalence", equivalence},
                {"edge_cases", edge_cases},
                {"errors", errors},
                {"worker_failure_propagates", worker_failure_propagates},
                {"reorder_buffer_is_bounded", reorder_buffer_is_bounded}});
}
