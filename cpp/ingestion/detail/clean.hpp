#pragma once

#include "../../shared/types.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <variant>

namespace semantic::ingestion::detail {
enum class DropReason {
    blank,
    malformed,
    not_post,
    non_english,
    invalid_text,
    invalid_timestamp,
};
inline constexpr std::size_t drop_reason_count = 6;

using LineResult = std::variant<Post, DropReason>;

using LineStep = LineResult (*)(std::string_view);

LineResult process_line(std::string_view line);

std::string normalize_text(std::string_view text);

bool has_valid_timestamp(std::string_view timestamp);

std::string_view strip_bom(std::string_view input);

class DropCounts {
public:
    void add(DropReason reason) { ++counts_[static_cast<std::size_t>(reason)]; }
    std::size_t operator[](DropReason reason) const { return counts_[static_cast<std::size_t>(reason)]; }
    DropCounts& operator+=(const DropCounts& other) {
        for (std::size_t i = 0; i < drop_reason_count; ++i) counts_[i] += other.counts_[i];
        return *this;
    }

private:
    std::array<std::size_t, drop_reason_count> counts_{};
};
}
