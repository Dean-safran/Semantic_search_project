#include "ingestion.hpp"

#include <sys/resource.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif

#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>

namespace {
double peak_memory_mib() {
#ifdef __APPLE__
    task_vm_info_data_t info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS &&
        count >= TASK_VM_INFO_REV3_COUNT)
        return static_cast<double>(info.ledger_phys_footprint_peak) / (1024.0 * 1024.0);
    throw std::runtime_error("task_info(TASK_VM_INFO) did not report the peak footprint");
#else
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0) throw std::runtime_error("getrusage failed");
    return static_cast<double>(usage.ru_maxrss) / 1024.0;
#endif
}
}

int main(int argc, char** argv) {
    if (argc != 6) {
        std::cerr << "usage: ingestion_measure RAW sequential|parallel|bounded_queue WORKERS BATCH QUEUE\n";
        return 2;
    }
    using Mode = semantic::IngestConfig::Mode;
    static const std::map<std::string, Mode> modes{
        {"sequential", Mode::sequential}, {"parallel", Mode::parallel}, {"bounded_queue", Mode::bounded_queue}};
    try {
        const auto mode = modes.find(argv[2]);
        if (mode == modes.end()) throw std::invalid_argument("unknown mode");
        const semantic::IngestConfig config{mode->second, std::stoul(argv[3]), std::stoul(argv[4]), std::stoul(argv[5])};
        semantic::Metrics metrics;
        const auto posts = semantic::load_and_clean_posts(metrics, argv[1], std::numeric_limits<std::size_t>::max(), config);

        const double peak_mib = peak_memory_mib();
        const auto& m = metrics.at("ingestion").metrics;
        const auto field = [&](const char* key) {
            const auto found = m.find(key);
            return found == m.end() ? std::string() : std::to_string(found->second);
        };
        std::cout << argv[2] << ',' << config.worker_count << ',' << config.batch_size << ',' << config.queue_capacity
                  << ',' << field("rows_read") << ',' << posts.size() << ',' << field("time_ms") << ','
                  << field("read_ms") << ',' << field("process_ms") << ',' << field("merge_ms") << ','
                  << field("reader_window_wait_ms") << ',' << field("reader_queue_wait_ms") << ',' << field("worker_idle_ms") << ',' << field("max_queue_depth")
                  << ',' << field("reorder_high_water") << ',' << peak_mib
                  << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
