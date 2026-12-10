#pragma once

#include "../ingestion.hpp"
#include "clean.hpp"
#include "collector.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace semantic::ingestion::detail {
struct RunStats {
    std::size_t rows_read = 0;
    DropCounts drops;
    double read_ms = 0;
    double process_ms = 0;
    double merge_ms = 0;
    double reader_window_wait_ms = 0;
    double reader_queue_wait_ms = 0;
    double worker_idle_ms = 0;
    std::size_t max_queue_depth = 0;
    std::size_t reorder_high_water = 0;
};

void run_sequential(const std::filesystem::path& source, LineStep step, OrderedCollector& collector,
                    RunStats& stats);
void run_parallel(const std::filesystem::path& source, const IngestConfig& config, LineStep step,
                  OrderedCollector& collector, RunStats& stats);
void run_bounded_queue(const std::filesystem::path& source, const IngestConfig& config, LineStep step,
                       OrderedCollector& collector, RunStats& stats);

std::vector<Post> load_with_step(Metrics& metrics, const std::filesystem::path& source, std::size_t limit,
                                 const IngestConfig& config, LineStep step);

std::string read_file(const std::filesystem::path& source);
std::vector<std::string_view> split_lines(std::string_view text);
}
