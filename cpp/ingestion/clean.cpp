#include "../shared/types.hpp"
#include <nlohmann/json.hpp>
#include <chrono>
#include <fstream>
#include <iostream>
#include <unordered_set>

using Json = nlohmann::json;
namespace semantic {
std::vector<Post> load_and_clean_posts(Metrics& metrics, const std::string& path, std::size_t limit) {
    auto start = std::chrono::steady_clock::now();
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot open raw input");
    input.exceptions(std::ios::badbit);
    std::vector<Post> posts;
    std::unordered_set<std::string> ids;
    std::size_t lines = 0, rejected = 0, duplicates = 0;
    std::string line;
    while (posts.size() < limit && std::getline(input, line)) {
        ++lines;
        try {
            auto row = Json::parse(line);
            const auto& post = row.at("post");
            Post p;
            p.id = post.at("uri");
            p.plain_text = post.at("record").at("text");
            p.timestamp = post.at("record").at("createdAt");
            p.user_handle = post.at("author").at("handle");
            const auto key = p.id.rfind('/');
            const auto first = p.plain_text.find_first_not_of(" \t\r\n");
            if (!p.id.starts_with("at://") || key+1 >= p.id.size() || p.user_handle.empty() ||
                p.timestamp.empty() || first == std::string::npos) {
                ++rejected;
                continue;
            }
            p.plain_text = p.plain_text.substr(first, p.plain_text.find_last_not_of(" \t\r\n")-first+1);
            p.url = "https://bsky.app/profile/" + p.user_handle + "/post/" + p.id.substr(key+1);
            if (!ids.insert(p.id).second) { ++duplicates; continue; }
            posts.push_back(std::move(p));
        } catch (const Json::exception&) { ++rejected; }
    }
    const double ms = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    metrics["ingestion"] = {{{"execution","sequential"}},
        {{"rows_read",double(lines)},{"posts",double(posts.size())},{"rejected",double(rejected)},
         {"duplicates",double(duplicates)},{"time_ms",ms},{"posts_per_second",ms ? posts.size()*1000/ms : 0}}};
    return posts;
}
void save_posts(const std::vector<Post>& posts, const std::string& path) {
    std::ofstream out(path);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    for (const auto& p : posts)
        out << Json{{"id",p.id},{"plain_text",p.plain_text},{"timestamp",p.timestamp},
                    {"user_handle",p.user_handle},{"url",p.url}}.dump() << '\n';
    out.close();
}
}
int main(int argc, char** argv) {
    if (argc != 4) { std::cerr << "usage: clean_posts RAW.jsonl CLEAN.jsonl LIMIT\n"; return 2; }
    try {
        semantic::Metrics metrics;
        auto posts = semantic::load_and_clean_posts(metrics,argv[1],std::stoull(argv[3]));
        if (posts.empty()) throw std::runtime_error("input contained no valid posts");
        semantic::save_posts(posts,argv[2]);
        std::cout << Json(metrics.at("ingestion").metrics).dump() << '\n';
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
