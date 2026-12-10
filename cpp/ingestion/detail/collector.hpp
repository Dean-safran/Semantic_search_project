#pragma once

#include "../../shared/types.hpp"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace semantic::ingestion::detail {
class OrderedCollector {
public:
    explicit OrderedCollector(std::size_t limit) : limit_{limit} {}
    OrderedCollector(const OrderedCollector&) = delete;
    OrderedCollector& operator=(const OrderedCollector&) = delete;

    bool full() const { return posts_.size() >= limit_; }

    void offer(Post&& post) {
        if (full()) return;
        if (ids_.contains(post.id)) {
            ++duplicate_ids_;
            return;
        }
        if (texts_.contains(post.plain_text)) {
            ++duplicate_texts_;
            return;
        }
        const Post& kept = posts_.emplace_back(std::move(post));
        ids_.insert(kept.id);
        texts_.insert(kept.plain_text);
    }

    void reserve(std::size_t expected) {
        const std::size_t n = std::min(expected, limit_);
        ids_.reserve(n);
        texts_.reserve(n);
    }

    std::size_t size() const { return posts_.size(); }
    std::size_t duplicate_ids() const { return duplicate_ids_; }
    std::size_t duplicate_texts() const { return duplicate_texts_; }

    std::vector<Post> take() {
        ids_.clear();
        texts_.clear();
        std::vector<Post> out;
        out.reserve(posts_.size());
        for (auto& post : posts_) out.push_back(std::move(post));
        posts_.clear();
        return out;
    }

private:
    std::size_t limit_;
    std::deque<Post> posts_;
    std::unordered_set<std::string_view> ids_;
    std::unordered_set<std::string_view> texts_;
    std::size_t duplicate_ids_ = 0;
    std::size_t duplicate_texts_ = 0;
};
}
