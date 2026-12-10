#include "ingestion.hpp"

#include <nlohmann/json.hpp>

#include <charconv>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
constexpr std::string_view usage =
    "usage: clean_posts RAW CLEAN LIMIT [--mode sequential|parallel|bounded_queue] "
    "[--workers N] [--batch N] [--queue N]\n";

std::size_t parse_count(std::string_view text, std::string_view what) {
    std::size_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size())
        throw std::invalid_argument(std::string(what) + " must be a non-negative integer: " + std::string(text));
    return value;
}

semantic::IngestConfig::Mode parse_mode(std::string_view text) {
    using Mode = semantic::IngestConfig::Mode;
    static const std::map<std::string_view, Mode> modes{
        {"sequential", Mode::sequential}, {"parallel", Mode::parallel}, {"bounded_queue", Mode::bounded_queue}};
    const auto found = modes.find(text);
    if (found == modes.end()) throw std::invalid_argument("unknown --mode: " + std::string(text));
    return found->second;
}
}

int main(int argc, char** argv) {
    if (argc < 4 || (argc - 4) % 2 != 0) {
        std::cerr << usage;
        return 2;
    }
    try {
        semantic::IngestConfig config;
        for (int i = 4; i < argc; i += 2) {
            const std::string_view flag = argv[i];
            const std::string_view value = argv[i + 1];
            if (flag == "--mode") config.mode = parse_mode(value);
            else if (flag == "--workers") config.worker_count = parse_count(value, "--workers");
            else if (flag == "--batch") config.batch_size = parse_count(value, "--batch");
            else if (flag == "--queue") config.queue_capacity = parse_count(value, "--queue");
            else {
                std::cerr << "unknown flag " << flag << '\n' << usage;
                return 2;
            }
        }
        const std::size_t limit = parse_count(argv[3], "LIMIT");

        semantic::Metrics metrics;
        const auto posts = semantic::load_and_clean_posts(metrics, argv[1], limit, config);
        if (posts.empty()) throw std::runtime_error("input contained no valid posts");
        semantic::save_posts(posts, argv[2]);

        const auto& m = metrics.at("ingestion");
        std::cout << nlohmann::json{{"setup", m.setup}, {"metrics", m.metrics}}.dump() << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
