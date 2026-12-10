#pragma once

#include "../shared/types.hpp"

#include <cstddef>
#include <filesystem>
#include <vector>

namespace semantic {
struct IngestConfig {
    enum class Mode { sequential, parallel, bounded_queue };
    Mode mode = Mode::sequential;
    std::size_t worker_count = 1;
    std::size_t batch_size = 1024;
    std::size_t queue_capacity = 8;
};

std::vector<Post> load_and_clean_posts(Metrics& metrics,
                                       const std::filesystem::path& source,
                                       std::size_t limit,
                                       const IngestConfig& config = {});

void save_posts(const std::vector<Post>& posts, const std::filesystem::path& output);
}
