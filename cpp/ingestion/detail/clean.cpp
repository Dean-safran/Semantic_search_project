#include "clean.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <utility>

namespace semantic::ingestion::detail {
namespace {
using Json = nlohmann::json;

constexpr std::string_view post_type = "app.bsky.feed.post";
constexpr std::string_view profile_prefix = "https://bsky.app/profile/";

Json* object_member(Json& node, const char* key) {
    const auto found = node.find(key);
    return found != node.end() && found->is_object() ? &*found : nullptr;
}

std::string* string_member(Json& node, const char* key) {
    const auto found = node.find(key);
    return found != node.end() && found->is_string() ? found->get_ptr<std::string*>() : nullptr;
}

std::string_view post_rkey(std::string_view uri) {
    constexpr std::string_view scheme = "at://";
    constexpr std::string_view collection = "/app.bsky.feed.post/";
    if (!uri.starts_with(scheme)) return {};
    const auto at = uri.find(collection, scheme.size());
    if (at == std::string_view::npos || at == scheme.size()) return {};
    if (uri.substr(scheme.size(), at - scheme.size()).find('/') != std::string_view::npos) return {};
    const auto rkey = uri.substr(at + collection.size());
    if (rkey.empty() || rkey.find('/') != std::string_view::npos) return {};
    return rkey;
}

constexpr char ascii_lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool is_english_tag(std::string_view tag) {
    return tag.size() >= 2 && ascii_lower(tag[0]) == 'e' && ascii_lower(tag[1]) == 'n' &&
           (tag.size() == 2 || tag[2] == '-');
}

bool has_english_tag(const Json& record) {
    const auto langs = record.find("langs");
    if (langs == record.end() || !langs->is_array()) return false;
    for (const auto& tag : *langs)
        if (tag.is_string() && is_english_tag(tag.get_ref<const std::string&>())) return true;
    return false;
}

struct CodePoint {
    char32_t value;
    std::size_t length;
};

CodePoint decode(std::string_view text, std::size_t at) {
    const auto lead = static_cast<unsigned char>(text[at]);
    std::size_t length = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (length > text.size() - at) length = text.size() - at;
    if (length == 1) return {lead, 1};
    char32_t value = lead & (0x7Fu >> length);
    for (std::size_t i = 1; i < length; ++i)
        value = (value << 6) | (static_cast<unsigned char>(text[at + i]) & 0x3Fu);
    return {value, length};
}

constexpr bool is_space(char32_t c) {
    return c == 0x20 || (c >= 0x09 && c <= 0x0D) || c == 0x85 || c == 0xA0 ||
           (c >= 0x2000 && c <= 0x200B) || c == 0x2028 || c == 0x2029 || c == 0x202F ||
           c == 0x205F || c == 0x3000;
}

constexpr bool is_removed(char32_t c) {
    return c < 0x20 || c == 0x7F || (c >= 0x80 && c <= 0x9F) || c == 0xFEFF;
}
}

std::string normalize_text(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool pending_space = false;
    for (std::size_t at = 0; at < text.size();) {
        const auto [value, length] = decode(text, at);
        const auto bytes = text.substr(at, length);
        at += length;
        if (is_space(value)) {
            pending_space = !out.empty();
            continue;
        }
        if (is_removed(value)) continue;
        if (pending_space) {
            out.push_back(' ');
            pending_space = false;
        }
        out.append(bytes);
    }
    return out;
}

bool has_valid_timestamp(std::string_view t) {
    constexpr std::string_view shape = "dddd-dd-ddTdd:dd:dd";
    if (t.size() < shape.size()) return false;
    for (std::size_t i = 0; i < shape.size(); ++i) {
        const bool ok = shape[i] == 'd' ? (t[i] >= '0' && t[i] <= '9') : t[i] == shape[i];
        if (!ok) return false;
    }
    return true;
}

std::string_view strip_bom(std::string_view input) {
    constexpr std::string_view bom = "\xEF\xBB\xBF";
    if (input.starts_with(bom)) input.remove_prefix(bom.size());
    return input;
}

LineResult process_line(std::string_view line) {
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty()) return DropReason::blank;

    Json row = Json::parse(line.begin(), line.end(), nullptr, false);
    if (row.is_discarded()) return DropReason::malformed;

    Json* const post = object_member(row, "post");
    if (post == nullptr) return DropReason::not_post;
    Json* const author = object_member(*post, "author");
    Json* const record = object_member(*post, "record");
    if (author == nullptr || record == nullptr) return DropReason::not_post;

    std::string* const uri = string_member(*post, "uri");
    std::string* const handle = string_member(*author, "handle");
    std::string* const did = string_member(*author, "did");
    std::string* const type = string_member(*record, "$type");
    std::string* const text = string_member(*record, "text");
    std::string* const created = string_member(*record, "createdAt");
    if (!uri || !handle || !did || !type || !text || !created) return DropReason::not_post;
    if (*type != post_type || did->empty()) return DropReason::not_post;
    const std::string_view rkey = post_rkey(*uri);
    if (rkey.empty()) return DropReason::not_post;

    if (!has_english_tag(*record)) return DropReason::non_english;

    std::string cleaned = normalize_text(*text);
    if (cleaned.empty()) return DropReason::invalid_text;

    if (!has_valid_timestamp(*created)) return DropReason::invalid_timestamp;

    Post result;
    result.user_handle = std::move(handle->empty() || *handle == "handle.invalid" ? *did : *handle);
    result.url.reserve(profile_prefix.size() + result.user_handle.size() + 6 + rkey.size());
    result.url.append(profile_prefix).append(result.user_handle).append("/post/").append(rkey);
    result.id = std::move(*uri);
    result.plain_text = std::move(cleaned);
    result.timestamp = std::move(*created);
    return result;
}
}
