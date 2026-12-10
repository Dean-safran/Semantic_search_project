#pragma once

#include <algorithm>
#include <chrono>
#include <concepts>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

namespace semantic::ingestion {
template <std::movable T>
class BoundedQueue {
public:
    explicit BoundedQueue(std::size_t capacity) : capacity_{capacity} {
        if (capacity == 0) throw std::invalid_argument("BoundedQueue capacity must be at least 1");
    }
    BoundedQueue(const BoundedQueue&) = delete;
    BoundedQueue& operator=(const BoundedQueue&) = delete;

    bool push(T item) {
        std::unique_lock lock(mutex_);
        if (items_.size() >= capacity_ && !closed_) {
            const auto start = Clock::now();
            not_full_.wait(lock, [&] { return items_.size() < capacity_ || closed_; });
            push_blocked_ += Clock::now() - start;
        }
        if (closed_) return false;
        items_.push_back(std::move(item));
        max_depth_ = std::max(max_depth_, items_.size());
        lock.unlock();
        not_empty_.notify_one();
        return true;
    }

    std::optional<T> pop() {
        std::unique_lock lock(mutex_);
        if (items_.empty() && !closed_) {
            const auto start = Clock::now();
            not_empty_.wait(lock, [&] { return !items_.empty() || closed_; });
            pop_blocked_ += Clock::now() - start;
        }
        if (items_.empty()) return std::nullopt;
        std::optional<T> item(std::move(items_.front()));
        items_.pop_front();
        lock.unlock();
        not_full_.notify_one();
        return item;
    }

    void close() {
        {
            std::scoped_lock lock(mutex_);
            closed_ = true;
        }
        not_full_.notify_all();
        not_empty_.notify_all();
    }

    double push_blocked_ms() const {
        std::scoped_lock lock(mutex_);
        return to_ms(push_blocked_);
    }
    double pop_blocked_ms() const {
        std::scoped_lock lock(mutex_);
        return to_ms(pop_blocked_);
    }
    std::size_t max_depth() const {
        std::scoped_lock lock(mutex_);
        return max_depth_;
    }

private:
    using Clock = std::chrono::steady_clock;
    static double to_ms(Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }

    const std::size_t capacity_;
    mutable std::mutex mutex_;
    std::condition_variable not_full_;
    std::condition_variable not_empty_;
    std::deque<T> items_;
    bool closed_ = false;
    Clock::duration push_blocked_{};
    Clock::duration pop_blocked_{};
    std::size_t max_depth_ = 0;
};
}
