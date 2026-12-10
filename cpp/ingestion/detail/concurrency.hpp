#pragma once

#include <exception>
#include <mutex>
#include <utility>

namespace semantic::ingestion::detail {
template <class F>
class ScopeExit {
public:
    explicit ScopeExit(F f) : f_(std::move(f)) {}
    ~ScopeExit() { f_(); }
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;

private:
    F f_;
};

class FirstError {
public:
    void capture() noexcept {
        std::scoped_lock lock(mutex_);
        if (!error_) error_ = std::current_exception();
    }
    void rethrow_if_set() const {
        if (error_) std::rethrow_exception(error_);
    }

private:
    std::mutex mutex_;
    std::exception_ptr error_;
};
}
