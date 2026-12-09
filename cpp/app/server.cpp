#include "index.hpp"
#include "search.hpp"
#include <httplib.h>
#include <nlohmann/json.hpp>
#include <deque>
#include <iostream>
#include <map>
#include <mutex>

using namespace semantic;
using Json = nlohmann::json;
namespace {
const std::string model = "all-MiniLM-L6-v2";
struct Session {
    QueryFeatures query;
    ScoreConfig scoring;
    SearchConfig config;
    SearchState state;
    std::size_t k, remaining;
};
Json measurement(const Measurement& m) {
    return {{"setup",m.setup},{"metrics",m.metrics}};
}
Json read_body(const httplib::Request& request) {
    auto body = Json::parse(request.body);
    if (!body.is_object()) throw std::invalid_argument("expected a JSON object");
    return body;
}
template<class Action> auto handler(Action action, std::mutex& mutex) {
    return [action, &mutex](const httplib::Request& request, httplib::Response& response) {
        try {
            std::lock_guard lock(mutex);
            response.set_content(action(request).dump(), "application/json");
        } catch (const std::exception& e) {
            response.status = 400;
            response.set_content(Json{{"error",e.what()}}.dump(), "application/json");
        }
    };
}
}
int main(int argc, char** argv) {
    if (argc != 8) {
        std::cerr << "usage: search_server POSTS MODEL_DIR EMBED_PORT UI_DIR PORT flat|nested INDEX_WORKERS\n";
        return 2;
    }
    try {
        Metrics metrics;
        IndexConfig build;
        const std::string layout = argv[6];
        if (layout != "flat" && layout != "nested") throw std::invalid_argument("unknown index layout");
        build.embedding_layout = layout == "flat" ? IndexConfig::Layout::flat : IndexConfig::Layout::nested;
        build.worker_count = std::stoul(argv[7]);
        build.build_mode = build.worker_count > 1 ? IndexConfig::Build::parallel : IndexConfig::Build::sequential;
        auto index = build_index(metrics, argv[1], {{model,argv[2]}}, build);
        httplib::Client encoder("127.0.0.1",std::stoi(argv[3]));
        encoder.set_read_timeout(30);
        auto embed = [&](const std::string& text, const std::string&) {
            auto res = encoder.Post("/embed",Json{{"text",text}}.dump(),"application/json");
            if (!res || res->status != 200) throw std::runtime_error("query encoder unavailable");
            return Json::parse(res->body).get<std::vector<float>>();
        };
        std::map<std::uint64_t,Session> sessions;
        std::uint64_t next_id = 0;
        std::deque<Json> history;
        auto page = [&](Session& session, std::uint64_t id) {
            auto hits = search(metrics,index,session.query,session.scoring,session.config,session.k,session.state);
            Json rows = Json::array();
            for (auto& [post,score] : hits)
                rows.push_back({{"id",post.id},{"text",post.plain_text},{"handle",post.user_handle},
                                {"url",post.url},{"timestamp",post.timestamp},{"score",score}});
            session.remaining -= rows.size();
            auto timings = measurement(metrics.at("search"));
            history.push_back(timings);
            if (history.size() > 64) history.pop_front();
            return Json{{"session",id},{"results",rows},{"remaining",session.remaining},{"measurement",timings}};
        };
        httplib::Server server;
        std::mutex mutex;
        if (!server.set_mount_point("/",argv[4])) throw std::runtime_error("UI directory unavailable");
        server.set_payload_max_length(16384);
        server.Post("/search", handler([&](const auto& request) {
            const auto b = read_body(request);
            const auto text = b.at("query").template get<std::string>();
            if (text.empty() || text.size() > 4096) throw std::invalid_argument("query must contain 1 to 4096 bytes");
            Session s{};
            s.k = b.value("k",10);
            s.remaining = index.size();
            s.config.worker_count = b.value("workers",1);
            if (!s.k || s.k > 100 || !s.config.worker_count || s.config.worker_count > 8)
                throw std::invalid_argument("page size must be 1–100 and workers 1–8");
            s.config.execution = s.config.worker_count > 1 ? Execution::parallel : Execution::sequential;
            const static std::map<std::string,Ranking> ranks{{"sort",Ranking::normal_sort},
                {"min_heap",Ranking::min_heap},{"max_heap",Ranking::max_heap}};
            s.config.ranking = ranks.at(b.value("ranking",std::string("sort")));
            const double weight = b.value("semantic_weight",0.7);
            if (!(weight >= 0 && weight <= 1)) throw std::invalid_argument("invalid semantic weight");
            if (weight > 0) s.scoring.methods.push_back({Comparator::cosine,model,weight});
            if (weight < 1) s.scoring.methods.push_back({Comparator::bm25,"",1-weight});
            s.query = prepare_query(text,s.scoring,embed);
            const auto id = ++next_id;
            auto result = page(s,id);
            if (sessions.size() >= 8) sessions.erase(sessions.begin());
            sessions.emplace(id,std::move(s));
            return result;
        },mutex));
        server.Post("/next",handler([&](const auto& req) {
            auto id = read_body(req).at("session").template get<std::uint64_t>();
            return page(sessions.at(id),id);
        },mutex));
        server.Delete("/session",handler([&](const auto& req) {
            sessions.erase(read_body(req).at("session").template get<std::uint64_t>());
            return Json::object();
        },mutex));
        server.Get("/metrics",handler([&](const auto&) {
            return Json{{"storage",measurement(metrics.at("storage"))},{"search_history",history}};
        },mutex));
        if (!server.listen("127.0.0.1",std::stoi(argv[5]))) throw std::runtime_error("cannot bind demo port");
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
