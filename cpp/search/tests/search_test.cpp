#include "fixture.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
using namespace semantic;
#define check(ok) do { if (!(ok)) throw std::runtime_error("failed: " #ok); } while (false)
void near(double got, double want) {check(std::abs(got-want)<1e-10);}
int main() {
    Fixture index(3);
    for (auto& v : index.embeddings) v.fill(0);
    index.embeddings[0][0] = -1;
    index.embeddings[1][0] = 1;
    index.embeddings[2][1] = 1;
    ScoreConfig bm{{{Comparator::bm25,"",1}}}, cos{{{Comparator::cosine,"fixture",1}}};
    ScoreConfig hybrid{{{Comparator::bm25,"",0.25},{Comparator::cosine,"fixture",0.75}}};
    auto q = prepare_query("SEARCH!",hybrid,[](auto&,auto&){
        std::vector<float> v(32); v[0]=1; return v;
    });
    check(q.tokens == std::vector<std::string>{"search"});
    near(score_post(q,index,0,bm), std::log(1.6)*4.4/3.2);
    near(score_post(q,index,1,bm),0);
    near(score_post(q,index,0,cos),-1);
    Metrics metrics;
    for (auto rank : {Ranking::normal_sort,Ranking::min_heap,Ranking::max_heap})
        for (auto n : {1,2,4,8}) {
            SearchConfig cfg{n==1 ? Execution::sequential : Execution::parallel,rank,static_cast<std::size_t>(n)};
            SearchState state;
            auto page = search(metrics,index,q,hybrid,cfg,1,state);
            check(page[0].post.id=="2"); near(page[0].score,0.75);
            page = search(metrics,index,q,hybrid,cfg,200,state);
            check(page.size()==2 && page[0].post.id=="1" && page[1].post.id=="3");
            near(page[0].score,0.625); near(page[1].score,0.25);
            check(!metrics.at("search").metrics.contains("scoring_ms"));
            check(search(metrics,index,q,hybrid,cfg,3,state).empty());
            state.reset();
            check(search(metrics,index,q,hybrid,cfg,1,state)[0].post.id=="2");
            auto empty_q = prepare_query("absent",bm);
            for (auto id : {"1","2","3"}) {
                auto result = search(metrics,index,empty_q,bm,cfg,1,state);
                check(result[0].post.id==id); near(result[0].score,0);
            }
        }
    Fixture larger(79);
    SearchState ref;
    auto all = search(metrics,larger,q,hybrid,{},100,ref);
    for (auto rank : {Ranking::normal_sort,Ranking::min_heap,Ranking::max_heap}) {
        for (auto workers : {1U,2U,4U,8U}) {
            SearchConfig cfg{Execution::parallel,rank,workers};
            SearchState state;
            std::size_t pos = 0;
            while (pos < all.size()) {
                auto p = search(metrics,larger,q,hybrid,cfg,7,state);
                check(!p.empty());
                for (auto& item : p) {
                    check(item.post.id==all.at(pos).post.id);
                    near(item.score, all.at(pos++).score);
                }
            }
            check(search(metrics,larger,q,hybrid,cfg,7,state).empty());
        }
    }
    Fixture empty(0);
    check(search(metrics,empty,q,hybrid,{},1,ref).empty());
    q.embeddings["fixture"].clear();
    try { search(metrics,index,q,cos,{Execution::parallel,Ranking::max_heap,2},1,ref); }
    catch (const std::invalid_argument&) {std::cout << "Search checks passed\n"; return 0;}
    throw std::runtime_error("expected dimension error");
}
