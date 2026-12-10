#include "bounded_queue.hpp"
#include "check.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <numeric>
#include <thread>
#include <vector>

using namespace ingestion_test;
using semantic::ingestion::BoundedQueue;
using namespace std::chrono_literals;

namespace {
void fifo() {
    BoundedQueue<int> q(3);
    for (int i = 0; i < 3; ++i) check(q.push(i), "push");
    for (int i = 0; i < 3; ++i) check(q.pop() == i, "FIFO order");
    check(q.max_depth() == 3, "max depth");
}

void zero_capacity_throws() {
    check_throws<std::invalid_argument>([] { BoundedQueue<int> q(0); }, "capacity 0");
}

void move_only_items() {
    BoundedQueue<std::unique_ptr<int>> q(1);
    check(q.push(std::make_unique<int>(7)), "push move-only");
    const auto item = q.pop();
    check(item && *item && **item == 7, "pop move-only");
}

void push_blocks_when_full() {
    BoundedQueue<int> q(1);
    q.push(1);
    std::atomic<bool> pushed{false};
    std::jthread producer([&] {
        q.push(2);
        pushed = true;
    });
    std::this_thread::sleep_for(50ms);
    check(!pushed, "push waits while full");
    check(q.pop() == 1, "pop frees space");
    producer.join();
    check(pushed, "push completes after pop");
    check(q.pop() == 2, "second item");
    check(q.push_blocked_ms() > 0, "blocked time recorded");
}

void close_wakes_blocked_pop() {
    BoundedQueue<int> q(1);
    std::optional<int> result = 0;
    std::jthread consumer([&] { result = q.pop(); });
    std::this_thread::sleep_for(20ms);
    q.close();
    consumer.join();
    check(!result.has_value(), "pop on a closed, empty queue returns nullopt");
}

void close_wakes_blocked_push() {
    BoundedQueue<int> q(1);
    q.push(1);
    bool accepted = true;
    std::jthread producer([&] { accepted = q.push(2); });
    std::this_thread::sleep_for(20ms);
    q.close();
    producer.join();
    check(!accepted, "push on a closed queue returns false");
}

void drain_after_close() {
    BoundedQueue<int> q(4);
    q.push(1);
    q.push(2);
    q.close();
    q.close();
    check(!q.push(3), "no push after close");
    check(q.pop() == 1 && q.pop() == 2, "remaining items drain");
    check(!q.pop(), "then nullopt");
}

void many_producers_and_consumers() {
    constexpr int producers = 4, consumers = 4, per_producer = 20000;
    BoundedQueue<int> q(8);
    std::vector<std::vector<int>> received(consumers);
    {
        std::vector<std::jthread> consumer_threads;
        for (int c = 0; c < consumers; ++c)
            consumer_threads.emplace_back([&, c] {
                while (auto item = q.pop()) received[static_cast<std::size_t>(c)].push_back(*item);
            });
        {
            std::vector<std::jthread> producer_threads;
            for (int p = 0; p < producers; ++p)
                producer_threads.emplace_back([&, p] {
                    for (int i = 0; i < per_producer; ++i) q.push(p * per_producer + i);
                });
        }
        q.close();
    }
    std::vector<int> all;
    for (const auto& r : received) all.insert(all.end(), r.begin(), r.end());
    std::sort(all.begin(), all.end());
    std::vector<int> expected(producers * per_producer);
    std::iota(expected.begin(), expected.end(), 0);
    check(all == expected, "every item exactly once");
    check(q.max_depth() <= 8, "capacity respected");
}
}

int main() {
    return run({{"fifo", fifo},
                {"zero_capacity_throws", zero_capacity_throws},
                {"move_only_items", move_only_items},
                {"push_blocks_when_full", push_blocks_when_full},
                {"close_wakes_blocked_pop", close_wakes_blocked_pop},
                {"close_wakes_blocked_push", close_wakes_blocked_push},
                {"drain_after_close", drain_after_close},
                {"many_producers_and_consumers", many_producers_and_consumers}});
}
