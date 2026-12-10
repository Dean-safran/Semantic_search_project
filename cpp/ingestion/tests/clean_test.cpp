#include "check.hpp"
#include "detail/clean.hpp"
#include "detail/collector.hpp"
#include "detail/modes.hpp"
#include "fixture.hpp"
#include "ingestion.hpp"

using namespace ingestion_test;
using semantic::Post;
using namespace semantic::ingestion::detail;

namespace {
Post expect_post(std::string_view line) {
    auto result = process_line(line);
    check(std::holds_alternative<Post>(result), "expected a post");
    return std::get<Post>(std::move(result));
}

void expect_drop(std::string_view line, DropReason reason, const std::string& what) {
    const auto result = process_line(line);
    check(std::holds_alternative<DropReason>(result) && std::get<DropReason>(result) == reason, what);
}

void valid_row() {
    const Post p = expect_post(raw_row(RawPost{}));
    check(p.id == "at://did:plc:alice/app.bsky.feed.post/3k1", "id is the full at:// URI");
    check(p.user_handle == "alice.bsky.social", "handle");
    check(p.plain_text == "Looking for a SWE internship", "text");
    check(p.url == "https://bsky.app/profile/alice.bsky.social/post/3k1", "url");
    check(p.timestamp == "2026-11-30T14:30:00Z", "timestamp kept verbatim");
}

void blank_and_crlf() {
    expect_drop("", DropReason::blank, "empty line");
    expect_drop("\r", DropReason::blank, "CR only");
    check(expect_post(raw_row(RawPost{}) + "\r").id.ends_with("/3k1"), "trailing CR removed");
}

void malformed() {
    expect_drop("{not json", DropReason::malformed, "not JSON");
    expect_drop(raw_row_with_bad_utf8("x"), DropReason::malformed, "ill-formed UTF-8 is rejected by the parser");
    expect_drop(R"({"post":{"uri":"at://d/app.bsky.feed.post/x","author":{"did":"d","handle":"h"},)"
                R"("record":{"$type":"app.bsky.feed.post","text":"\ud800","createdAt":"2026-11-30T14:30:00Z",)"
                R"("langs":["en"]}}})",
                DropReason::malformed, "unpaired surrogate is rejected by the parser");
}

void not_post() {
    expect_drop(R"([1,2])", DropReason::not_post, "array");
    expect_drop(R"({"kind":"identity"})", DropReason::not_post, "no post object");
    expect_drop(R"({"post":{"uri":"at://d/app.bsky.feed.post/x"}})", DropReason::not_post, "no author or record");
    auto row = nlohmann::json::parse(raw_row(RawPost{}));
    row["post"]["record"]["text"] = 5;
    expect_drop(row.dump(), DropReason::not_post, "text not a string");
    row = nlohmann::json::parse(raw_row(RawPost{}));
    row["post"]["record"]["$type"] = "app.bsky.feed.like";
    expect_drop(row.dump(), DropReason::not_post, "wrong record type");
    for (const char* uri : {"https://x/app.bsky.feed.post/1", "at://d/app.bsky.feed.post/", "at:///app.bsky.feed.post/1",
                            "at://d/app.bsky.feed.like/1", "at://d/app.bsky.feed.post/1/2"}) {
        row = nlohmann::json::parse(raw_row(RawPost{}));
        row["post"]["uri"] = uri;
        expect_drop(row.dump(), DropReason::not_post, std::string("bad uri ") + uri);
    }
    row = nlohmann::json::parse(raw_row(RawPost{}));
    row["post"]["author"]["did"] = "";
    expect_drop(row.dump(), DropReason::not_post, "empty did");
}

void language() {
    for (const auto& tags : {nlohmann::json::array({"en"}), nlohmann::json::array({"EN-us"}),
                             nlohmann::json::array({"ja", "en-GB"})}) {
        RawPost p;
        p.langs = tags;
        expect_post(raw_row(p));
    }
    for (const auto& tags : {nlohmann::json(nullptr), nlohmann::json::array(), nlohmann::json::array({"eng"}),
                             nlohmann::json::array({"enm"}), nlohmann::json::array({"e"}), nlohmann::json("en"),
                             nlohmann::json::array({1})}) {
        RawPost p;
        p.langs = tags;
        expect_drop(raw_row(p), DropReason::non_english, "langs " + tags.dump());
    }
}

void text_normalization() {
    check(normalize_text("  a \t\n b  ") == "a b", "collapse and trim ASCII whitespace");
    check(normalize_text("a b c​d e f　g") == "a b c d e f g", "Unicode spaces");
    check(normalize_text("line two three\u0085four\rfive") == "line two three four five", "line separators");
    check(normalize_text("﻿a﻿b") == "ab", "U+FEFF removed anywhere");
    check(normalize_text("a\x01" "b\x7F" "c\u0080d\u009F") == "abcd", "control characters removed");
    check(normalize_text("a ﻿ b") == "a b", "removal does not split a space run");
    const std::string family = "\U0001F468‍\U0001F469‍\U0001F467";
    check(normalize_text(family) == family, "zero-width joiners kept");
    check(normalize_text("‌") == "‌", "ZWNJ kept");
    check(normalize_text("café \U0001F600") == "café \U0001F600", "multibyte text unchanged");
    check(normalize_text(" ​　 ").empty(), "only spaces");
    check(normalize_text("abc\xE2\x80").size() <= 5, "truncated sequence stays in bounds");
    RawPost p;
    p.text = " ​\t ";
    expect_drop(raw_row(p), DropReason::invalid_text, "empty after normalization");
}

void timestamp() {
    check(has_valid_timestamp("2026-11-30T14:30:00Z"), "Z");
    check(has_valid_timestamp("2026-11-30T14:30:00.123+05:00"), "fraction and offset");
    check(!has_valid_timestamp("2026-11-30 14:30:00Z"), "space separator");
    check(!has_valid_timestamp("2026-11-30T14:30"), "too short");
    check(!has_valid_timestamp("20x6-11-30T14:30:00Z"), "non-digit");
    RawPost p;
    p.created = "yesterday";
    expect_drop(raw_row(p), DropReason::invalid_timestamp, "invalid createdAt");
}

void handle_fallback() {
    for (const char* handle : {"handle.invalid", ""}) {
        RawPost p;
        p.handle = handle;
        const Post post = expect_post(raw_row(p));
        check(post.user_handle == "did:plc:alice", "DID replaces handle");
        check(post.url == "https://bsky.app/profile/did:plc:alice/post/3k1", "URL uses DID");
    }
}

void bom_and_lines() {
    check(strip_bom("\xEF\xBB\xBF{}") == "{}", "BOM removed");
    check(strip_bom("{}") == "{}", "no BOM");
    check(split_lines("").empty(), "empty text");
    check(split_lines("a\n").size() == 1, "no element after final newline");
    check((split_lines("a\n\nb") == std::vector<std::string_view>{"a", "", "b"}), "blank line kept");
    check((split_lines("a\nb") == std::vector<std::string_view>{"a", "b"}), "no final newline");
}

Post make_post(std::string id, std::string text) {
    return Post{std::move(id), "h", std::move(text), "u", "t"};
}

void collector() {
    OrderedCollector c(3);
    c.offer(make_post("1", "a"));
    c.offer(make_post("1", "b"));
    c.offer(make_post("2", "a"));
    c.offer(make_post("3", "c"));
    check(!c.full(), "two kept");
    c.offer(make_post("4", "d"));
    check(c.full(), "limit reached");
    c.offer(make_post("5", "e"));
    check(c.duplicate_ids() == 1 && c.duplicate_texts() == 1, "duplicate counts");
    const auto posts = c.take();
    check(posts.size() == 3 && posts[0].id == "1" && posts[1].id == "3" && posts[2].id == "4", "first occurrence wins");

    OrderedCollector none(0);
    check(none.full(), "limit 0 starts full");
    none.offer(make_post("1", "a"));
    check(none.take().empty(), "limit 0 keeps nothing");

    OrderedCollector many(100000);
    for (int i = 0; i < 50000; ++i) many.offer(make_post(std::to_string(i), "t" + std::to_string(i)));
    for (int i = 0; i < 50000; ++i) many.offer(make_post(std::to_string(i), "x"));
    check(many.size() == 50000 && many.duplicate_ids() == 50000, "views stay valid while growing");
}

void save_format() {
    TempDir dir;
    const auto out = dir.path / "nested" / "posts.jsonl";
    std::vector<Post> posts{
        Post{"at://d/app.bsky.feed.post/1", "alice.bsky.social", "say \"hi\"\\ café \U0001F600",
             "https://bsky.app/profile/alice.bsky.social/post/1", "2026-11-30T14:30:00Z"},
        Post{"2", "b", "x", "u", "t"}};
    semantic::save_posts(posts, out);
    const std::string expected =
        "{\"id\":\"at://d/app.bsky.feed.post/1\",\"user_handle\":\"alice.bsky.social\","
        "\"plain_text\":\"say \\\"hi\\\"\\\\ café \U0001F600\","
        "\"url\":\"https://bsky.app/profile/alice.bsky.social/post/1\",\"timestamp\":\"2026-11-30T14:30:00Z\"}\n"
        "{\"id\":\"2\",\"user_handle\":\"b\",\"plain_text\":\"x\",\"url\":\"u\",\"timestamp\":\"t\"}\n";
    check(file_bytes(out) == expected, "field order, escaping, raw UTF-8, newline after every row");

    semantic::save_posts({}, out);
    check(file_bytes(out).empty(), "empty vector writes an empty file");
}

void save_strong_guarantee() {
    TempDir dir;
    const auto out = dir.path / "posts.jsonl";
    write_file(out, "previous\n");
    const std::vector<Post> bad{make_post("1", "ok"), make_post("2", "bad \xC3\x28")};
    check_throws<std::exception>([&] { semantic::save_posts(bad, out); }, "invalid UTF-8 cannot be written");
    check(file_bytes(out) == "previous\n", "target unchanged after a failed write");
    check(!fs::exists(dir.path / "posts.jsonl.tmp"), "temporary file removed");

    fs::permissions(dir.path, fs::perms::owner_read | fs::perms::owner_exec);
    check_throws<std::exception>([&] { semantic::save_posts({make_post("1", "a")}, out); }, "unwritable directory");
    fs::permissions(dir.path, fs::perms::owner_all);
    check(file_bytes(out) == "previous\n", "target unchanged when the directory is not writable");
}
}

int main() {
    return run({{"valid_row", valid_row},
                {"blank_and_crlf", blank_and_crlf},
                {"malformed", malformed},
                {"not_post", not_post},
                {"language", language},
                {"text_normalization", text_normalization},
                {"timestamp", timestamp},
                {"handle_fallback", handle_fallback},
                {"bom_and_lines", bom_and_lines},
                {"collector", collector},
                {"save_format", save_format},
                {"save_strong_guarantee", save_strong_guarantee}});
}
