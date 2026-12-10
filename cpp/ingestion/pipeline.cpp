#include "bounded_queue.hpp"
#include "detail/concurrency.hpp"
#include "detail/modes.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <fstream>
#include <limits>
#include <map>
#include <semaphore>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace semantic::ingestion::detail {
namespace {
using Clock = std::chrono::steady_clock;

struct RawBatch {
    std::size_t seq = 0;
    std::string bytes;
    std::vector<std::pair<std::size_t, std::size_t>> lines;
};

struct CleanBatch {
    std::size_t seq = 0;
    std::size_t rows = 0;
    std::size_t raw_bytes = 0;
    std::vector<Post> posts;
    DropCounts drops;
};

using Window = std::counting_semaphore<>;

std::ptrdiff_t window_size(const IngestConfig& config) {
    const auto cap = static_cast<std::size_t>(Window::max() / 2);
    const std::size_t a = std::min(config.queue_capacity, cap);
    const std::size_t b = std::min(config.worker_count, cap);
    return static_cast<std::ptrdiff_t>(std::min(a + b, cap));
}
}

void run_bounded_queue(const std::filesystem::path& source, const IngestConfig& config, LineStep step,
                       OrderedCollector& collector, RunStats& stats) {
    std::ifstream in(source, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open " + source.string());

    const std::ptrdiff_t window = window_size(config);
    BoundedQueue<RawBatch> input(config.queue_capacity);
    BoundedQueue<CleanBatch> output(config.queue_capacity);
    Window tokens(window);
    std::atomic<std::size_t> active_workers{config.worker_count};
    std::atomic<bool> stopping{false};
    FirstError error;
    Clock::duration window_wait{};

    const auto shutdown = [&] {
        if (stopping.exchange(true)) return;
        input.close();
        output.close();
        tokens.release(window);
    };

    std::error_code size_error;
    const auto file_bytes = std::filesystem::file_size(source, size_error);
    const auto presize = [&](const CleanBatch& first) {
        if (size_error || first.raw_bytes == 0) return;
        const double rows = static_cast<double>(file_bytes) / static_cast<double>(first.raw_bytes) *
                            static_cast<double>(first.rows);
        collector.reserve(static_cast<std::size_t>(rows));
    };

    std::size_t next_seq = 0;
    std::map<std::size_t, CleanBatch> reorder;
    std::size_t reorder_high_water = 0;
    {
        std::vector<std::jthread> threads;
        const ScopeExit guard(shutdown);
        threads.reserve(config.worker_count + 1);

        threads.emplace_back([&] {
            const ScopeExit end_of_input([&] { input.close(); });
            try {
                const auto send = [&](RawBatch& batch) {
                    const auto wait_start = Clock::now();
                    tokens.acquire();
                    window_wait += Clock::now() - wait_start;
                    if (stopping.load(std::memory_order_relaxed)) return false;
                    return input.push(std::move(batch));
                };
                std::size_t seq = 0;
                RawBatch batch;
                batch.lines.reserve(config.batch_size);
                std::string line;
                bool first_line = true;
                while (std::getline(in, line)) {
                    std::string_view view = line;
                    if (first_line) {
                        view = strip_bom(view);
                        first_line = false;
                    }
                    batch.lines.emplace_back(batch.bytes.size(), view.size());
                    batch.bytes.append(view);
                    if (batch.lines.size() == config.batch_size) {
                        const std::size_t bytes_hint = batch.bytes.size();
                        if (!send(batch)) return;
                        batch = RawBatch{};
                        batch.seq = ++seq;
                        batch.bytes.reserve(bytes_hint);
                        batch.lines.reserve(config.batch_size);
                    }
                }
                if (in.bad()) throw std::runtime_error("cannot read " + source.string());
                if (!batch.lines.empty()) send(batch);
            } catch (...) {
                error.capture();
                shutdown();
            }
        });

        for (std::size_t worker = 0; worker < config.worker_count; ++worker) {
            threads.emplace_back([&] {
                const ScopeExit last_out([&] {
                    if (active_workers.fetch_sub(1, std::memory_order_acq_rel) == 1) output.close();
                });
                try {
                    while (auto raw = input.pop()) {
                        CleanBatch clean;
                        clean.seq = raw->seq;
                        clean.rows = raw->lines.size();
                        clean.raw_bytes = raw->bytes.size() + raw->lines.size();
                        clean.posts.reserve(raw->lines.size());
                        const std::string_view bytes = raw->bytes;
                        for (const auto [offset, length] : raw->lines) {
                            auto result = step(bytes.substr(offset, length));
                            if (auto* post = std::get_if<Post>(&result))
                                clean.posts.push_back(std::move(*post));
                            else
                                clean.drops.add(std::get<DropReason>(result));
                        }
                        if (!output.push(std::move(clean))) return;
                    }
                } catch (...) {
                    error.capture();
                    shutdown();
                }
            });
        }

        while (auto batch = output.pop()) {
            reorder.emplace(batch->seq, std::move(*batch));
            reorder_high_water = std::max(reorder_high_water, reorder.size());
            while (!reorder.empty() && reorder.begin()->first == next_seq) {
                CleanBatch& ready = reorder.begin()->second;
                if (next_seq == 0) presize(ready);
                stats.rows_read += ready.rows;
                stats.drops += ready.drops;
                for (auto& post : ready.posts) {
                    if (collector.full()) break;
                    collector.offer(std::move(post));
                }
                reorder.erase(reorder.begin());
                ++next_seq;
                tokens.release();
            }
            if (collector.full()) {
                shutdown();
                break;
            }
        }
    }
    error.rethrow_if_set();

    stats.reader_window_wait_ms = std::chrono::duration<double, std::milli>(window_wait).count();
    stats.reader_queue_wait_ms = input.push_blocked_ms();
    stats.worker_idle_ms = input.pop_blocked_ms();
    stats.max_queue_depth = input.max_depth();
    stats.reorder_high_water = reorder_high_water;
}
}
