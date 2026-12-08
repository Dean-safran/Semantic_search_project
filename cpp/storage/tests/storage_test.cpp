#include "index.hpp"
#include "search.hpp"
#include <array>
#include <fstream>
#include <random>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace semantic;

namespace {
struct TempDir {
    fs::path path = fs::temp_directory_path() / ("semantic-storage-" + std::to_string(std::random_device{}()));
    TempDir() {
        if (!fs::create_directory(path)) throw std::runtime_error("temporary directory collision");
    }
    ~TempDir() { std::error_code ignored; fs::remove_all(path, ignored); }
};
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void write(const fs::path& path, const std::string& text) {
    std::ofstream out(path);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << text;
}
}

int main() {
    TempDir temp;
    auto posts = temp.path / "posts.jsonl";
    auto metadata = temp.path / "metadata.json";
    auto embeddings = temp.path / "embeddings.jsonl";
    const std::string corpus = R"({"id":"a","user_handle":"u","plain_text":"Search, SEARCH!","url":"","timestamp":""}
{"id":"b","user_handle":"u","plain_text":"search tips","url":"","timestamp":""}
{"id":"c","user_handle":"u","plain_text":"garden tips","url":"","timestamp":""}
)";
    write(posts, corpus);
    Metrics metrics;
    auto lexical = build_index(metrics, posts, {});
    check(lexical.size() == 3 && lexical.get_doc_length(0) == 2, "post counts");
    check(lexical.get_term_frequency(0,"search") == 2, "repeated term");
    const auto& stats = lexical.get_corpus_stats();
    check(stats.document_frequency.at("search") == 2 && stats.average_post_length == 2, "corpus stats");
    ScoreConfig bm{{{Comparator::bm25, "", 1}}};
    auto query = prepare_query("SEARCH!", bm);
    SearchState state;
    for (const auto id : {"a","b","c"}) {
        auto page = search(metrics, lexical, query, bm, {}, 1, state);
        check(page.size() == 1 && page.front().post.id == id, "BM25 page order");
    }
    check(search(metrics, lexical, query, bm, {}, 1, state).empty(), "page exhaustion");
    const std::string meta = R"({"model_name":"tiny","dimension":2,"post_count":3})";
    write(metadata, meta);
    const std::string vectors = R"({"post_id":"c","embedding":[1,0]}
{"post_id":"a","embedding":[-1,0]}
{"post_id":"b","embedding":[0,1]}
)";
    write(embeddings, vectors);
    EmbeddingDirs dirs{{"tiny", temp.path}};
    auto index = build_index(metrics, posts, dirs);
    check(index.get_embedding("tiny",index.row_for_id("a"))[0] == -1, "ID alignment");
    check(metrics.at("storage").metrics.at("embedding_payload_bytes") == 24, "embedding bytes");
    ScoreConfig hybrid{{{Comparator::bm25,"",0.25},{Comparator::cosine,"tiny",0.75}}};
    query.embeddings["tiny"] = {1,0};
    auto page = search(metrics,index,query,hybrid,{},3,state);
    check(page.size()==3 && page[0].post.id=="c" && page[1].post.id=="b" && page[2].post.id=="a",
          "hybrid ranking");

    auto rejects = [&] {
        try { (void)build_index(metrics, posts, dirs); }
        catch (const std::exception&) { return; }
        throw std::runtime_error("invalid dataset accepted");
    };
    for (const auto invalid : {"", R"({"post_id":"z","embedding":[1,0]})",
                               R"({"post_id":"a","embedding":[1]})",
                               R"({"post_id":"a","embedding":[1,"x"]})"}) {
        write(embeddings, invalid);
        rejects();
    }
    write(embeddings, vectors + R"({"post_id":"a","embedding":[1,0]})");
    rejects();
    write(embeddings, vectors);
    write(metadata, R"({"model_name":"other","dimension":2,"post_count":3})");
    rejects();
    write(metadata, meta);
    write(posts, corpus + corpus);
    rejects();
    write(posts, "");
    auto empty = build_index(metrics, posts, {});
    check(empty.size()==0 && empty.get_corpus_stats().average_post_length==0, "empty corpus");
}
