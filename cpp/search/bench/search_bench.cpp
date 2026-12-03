#include "../tests/fixture.hpp"
#include <iostream>
using namespace semantic;
int main() {
    ScoreConfig scoring{{{Comparator::cosine,"fixture",0.7},{Comparator::bm25,"",0.3}}};
    QueryFeatures q{{"search"},{{"fixture",std::vector<float>(32,0.25F)}}};
    std::cout << "posts,ranking,workers,repeat,scoring_ms,first_page_ms,merge_ms,next_page_ms,cached_score_and_row_bytes\n";
    for (auto n : {1000,10000,100000}) {
        Fixture idx(n);
        for (auto rank : {Ranking::normal_sort,Ranking::min_heap,Ranking::max_heap})
            for (auto w : {1U,2U,4U,8U})
                for (int repeat = 1; repeat <= 5; ++repeat) {
                    SearchState state;
                    Metrics metrics;
                    SearchConfig cfg{w==1 ? Execution::sequential : Execution::parallel,rank,w};
                    search(metrics,idx,q,scoring,cfg,25,state);
                    const auto first = metrics.at("search");
                    search(metrics,idx,q,scoring,cfg,25,state);
                    std::cout << n << ',' << first.setup.at("ranking") << ',' << w << ',' << repeat
                        << ',' << first.metrics.at("scoring_ms") << ',' << first.metrics.at("first_page_ms")
                        << ',' << first.metrics.at("merge_ms") << ',' << metrics.at("search").metrics.at("next_page_ms")
                        << ',' << first.metrics.at("cached_score_and_row_bytes") << '\n';
                }
    }
}
