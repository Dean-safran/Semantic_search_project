#include "index.hpp"
#include <chrono>
#include <iostream>
#include <sys/resource.h>

// One fresh process per sample keeps peak resident memory comparable.
int main(int argc, char** argv) {
    if (argc != 4) return 2;
    using namespace semantic;
    const std::filesystem::path dir = argv[1];
    const auto workers = std::stoul(argv[3]);
    const IndexConfig config{
        std::string(argv[2]) == "flat" ? IndexConfig::Layout::flat : IndexConfig::Layout::nested,
        workers == 1 ? IndexConfig::Build::sequential : IndexConfig::Build::parallel, workers};
    Metrics metrics;
    auto index = build_index(metrics, dir / "posts.jsonl", {{"fixture",dir}}, config);
    auto start = std::chrono::steady_clock::now();
    double checksum = 0;
    constexpr int scans = 10;
    for (int pass = 0; pass < scans; ++pass)
        for (std::size_t i = 0; i < index.size(); ++i)
            for (float value : index.get_embedding("fixture",i)) checksum += value;
    const double scan = std::chrono::duration<double,std::milli>(
        std::chrono::steady_clock::now()-start).count() / scans;
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0) return 1;
#ifdef __APPLE__
    constexpr double rss_to_mib = 1.0 / (1024 * 1024);
#else
    constexpr double rss_to_mib = 1.0 / 1024;
#endif
    const auto& m = metrics.at("storage").metrics;
    std::cout << m.at("build_ms") << ',' << m.at("stats_ms") << ',' << m.at("merge_ms") << ','
              << scan << ',' << usage.ru_maxrss * rss_to_mib << ',' << checksum << '\n';
}
