#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <random>
#include <string>
#include <vector>

namespace ingestion_test {
struct RawPost {
    std::string did = "did:plc:alice";
    std::string rkey = "3k1";
    std::string handle = "alice.bsky.social";
    std::string text = "Looking for a SWE internship";
    std::string created = "2026-11-30T14:30:00Z";
    nlohmann::json langs = nlohmann::json::array({"en"});
};

inline std::string raw_row(const RawPost& p) {
    nlohmann::json row;
    auto& post = row["post"];
    post["uri"] = "at://" + p.did + "/app.bsky.feed.post/" + p.rkey;
    post["author"] = {{"did", p.did}, {"handle", p.handle}};
    post["record"] = {{"$type", "app.bsky.feed.post"}, {"text", p.text}, {"createdAt", p.created}};
    if (!p.langs.is_null()) post["record"]["langs"] = p.langs;
    return row.dump();
}

inline std::string raw_row_with_bad_utf8(const std::string& rkey) {
    return R"({"post":{"uri":"at://did:plc:bad/app.bsky.feed.post/)" + rkey +
           R"(","author":{"did":"did:plc:bad","handle":"bad.bsky.social"},)"
           R"("record":{"$type":"app.bsky.feed.post","text":"broken )" "\xC3\x28" R"( text",)"
           R"("createdAt":"2026-11-30T14:30:00Z","langs":["en"]}}})";
}

struct Corpus {
    std::string bytes;
    std::size_t lines = 0;
};

inline Corpus make_corpus(unsigned seed, std::size_t rows) {
    static const std::vector<std::string> words = {
        "rust", "cpp", "feeds", "custom", "algorithm", "bluesky", "search", "ranking", "intern",
        "coffee", "music", "weekend", "deadline", "threads", "cache", "vector", "queue", "post"};
    std::mt19937 rng(seed);
    const auto pick = [&](std::size_t n) { return std::uniform_int_distribution<std::size_t>(0, n - 1)(rng); };
    std::vector<std::string> post_rows;
    std::vector<std::string> texts;
    Corpus corpus;
    corpus.bytes = "\xEF\xBB\xBF";
    for (std::size_t i = 0; i < rows; ++i) {
        RawPost p;
        p.did = "did:plc:user" + std::to_string(pick(50));
        p.rkey = "r" + std::to_string(i);
        p.handle = "user" + std::to_string(pick(50)) + ".bsky.social";
        p.text = words[pick(words.size())] + " " + words[pick(words.size())] + " " + std::to_string(i);
        std::string line;
        switch (pick(20)) {
            case 0: line = post_rows.empty() ? raw_row(p) : post_rows[pick(post_rows.size())]; break;
            case 1:
                if (!texts.empty()) p.text = texts[pick(texts.size())];
                line = raw_row(p);
                break;
            case 2: line = "{\"post\": {\"uri\": broken"; break;
            case 3: line = ""; break;
            case 4: p.langs = nlohmann::json::array({"ja"}); line = raw_row(p); break;
            case 5: p.langs = nullptr; line = raw_row(p); break;
            case 6: line = raw_row_with_bad_utf8(p.rkey); break;
            case 7: p.text = "  ​\t 　 "; line = raw_row(p); break;
            case 8: p.created = "yesterday"; line = raw_row(p); break;
            case 9: p.handle = "handle.invalid"; line = raw_row(p); break;
            case 10: p.text = "tabs\tand nbsp separator " + std::to_string(i); line = raw_row(p); break;
            case 11: line = R"({"kind":"identity"})"; break;
            default: line = raw_row(p); break;
        }
        if (line.starts_with("{\"post\"") && line.find("broken") == std::string::npos) {
            post_rows.push_back(line);
            texts.push_back(p.text);
        }
        corpus.bytes += line;
        if (i + 1 < rows) corpus.bytes += (pick(5) == 0 ? "\r\n" : "\n");
    }
    corpus.lines = rows;
    return corpus;
}
}
