/*
 * PROJECT : FINCH
 * FILE    : test_ranking.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <vector>
#include <cmath>

#include <finch/index/inverted_index.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/query/candidates.hpp>
#include <finch/query/query.hpp>
#include <finch/query/ranking.hpp>
#include <finch/text/english_tokenizer.hpp>
#include <finch/text/text_pipeline.hpp>

using finch::base::DocumentId;
using finch::base::Result;
using finch::index::IndexDocument;
using finch::index::InvertedIndex;
using finch::index::InvertedIndexLimits;
using finch::index::WeightedIndex;
using finch::query::Query;
using finch::query::QueryLimits;
using finch::query::QueryMode;
using finch::query::RankedDocuments;
using finch::query::RankingLimits;
using finch::query::rank_candidates;
using finch::text::EnglishTokenizer;
using finch::text::StopWords;
using finch::text::TextPipeline;
using finch::text::TextPipelineLimits;

namespace {
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();

const TextPipelineLimits text_limits{
    {10000, 10000}, {10000, 1000, 1000, 10000}, {1000, 10000, 1000, 1000, 10000, 1000, 10000}};
const QueryLimits query_limits{text_limits, maximum};

InvertedIndexLimits index_limits() {
    return {{1000, 10000, 100, 1000, 10000}, 100, maximum, maximum, 100};
}

// 用文档列表构建加权索引
WeightedIndex build(const std::vector<IndexDocument> &documents) {
    auto raw = InvertedIndex::build(documents, index_limits());
    CHECK(raw);
    auto weighted = WeightedIndex::build(std::move(raw).value(), {100, 1000, 10000});
    CHECK(weighted);
    return std::move(weighted).value();
}

std::unique_ptr<TextPipeline> make_pipeline() {
    auto stops = StopWords::parse({}, {100, 10, 10, 100});
    CHECK(stops);
    auto pipeline =
        TextPipeline::create(std::make_unique<EnglishTokenizer>(), std::move(stops).value());
    CHECK(pipeline);
    return std::move(pipeline).value();
}

Query q(const TextPipeline &pipeline, std::string_view text, QueryMode mode = QueryMode::any) {
    auto result = Query::from_text(text, pipeline, {mode, 1}, query_limits);
    CHECK(result);
    return std::move(result).value();
}

bool near(double actual, double expected) {
    return std::isfinite(actual) && std::abs(actual - expected) <= 2e-14;
}

template <typename T>
bool fails(const Result<T> &result, std::string_view context) {
    return !result && result.error().context == context;
}
} // namespace

int main() {
    auto pipeline = make_pipeline();
    const RankingLimits budget{{100, 1000, 100}, 10000};

    // 1. 3-4-5 单文档：N=DF=1 时 IDF=1，a:3 b:4 的单位向量 (.6, .8)
    {
        auto triangle = build({{DocumentId{7}, {{{"a", 3}, {"b", 4}}, 7}}});
        for (const auto mode : {QueryMode::all, QueryMode::any}) {
            auto a = rank_candidates(q(*pipeline, "a", mode), triangle, budget);
            CHECK(a && near(a.value()[0].score, 0.6));
            auto b = rank_candidates(q(*pipeline, "b", mode), triangle, budget);
            CHECK(b && near(b.value()[0].score, 0.8));
            auto ab = rank_candidates(q(*pipeline, "a b", mode), triangle, budget);
            CHECK(ab && near(ab.value()[0].score, 1.4 / std::sqrt(2.0)));
        }
        auto unknown = rank_candidates(q(*pipeline, "a unknown unknown"), triangle, budget);
        CHECK(unknown && near(unknown.value()[0].score, 0.6));
        auto repeated = rank_candidates(q(*pipeline, "a a a a"), triangle, budget);
        CHECK(repeated && near(repeated.value()[0].score, 0.6));

        auto and_unknown =
            rank_candidates(q(*pipeline, "a unknown", QueryMode::all), triangle, budget);
        CHECK(and_unknown && and_unknown.value().empty());

        auto all_unknown = rank_candidates(q(*pipeline, "unknown"), triangle, budget);
        CHECK(all_unknown && all_unknown.value().empty());
    }

    // 2. 三篇对称文档：分数相同按 DocumentId 升序；重复 TF 改变方向与胜者
    {
        const std::vector<IndexDocument> documents{{DocumentId{maximum}, {{{"a", 1}, {"b", 3}}, 4}},
            {DocumentId{99}, {{{"a", 3}, {"b", 1}}, 4}},
            {DocumentId{0}, {{{"a", 3}, {"b", 1}}, 4}}};
        auto index = build(documents);
        auto ranked = rank_candidates(q(*pipeline, "a b"), index, {{2, 6, 3}, 6});
        CHECK(ranked);
        CHECK(ranked.value().size() == 3);
        CHECK(ranked.value()[0].document_id == DocumentId{0});
        CHECK(ranked.value()[1].document_id == DocumentId{99});
        CHECK(ranked.value()[2].document_id == DocumentId{maximum});
        CHECK(ranked.value()[0].score == ranked.value()[1].score);
        CHECK(ranked.value()[1].score == ranked.value()[2].score);
        CHECK(near(ranked.value()[0].score, 4.0 / std::sqrt(20.0)));

        auto repeated = rank_candidates(q(*pipeline, "b b b a"), index, budget);
        CHECK(repeated);
        CHECK(repeated.value().front().document_id == DocumentId{maximum});
        CHECK(near(repeated.value().front().score, 1.0));
        CHECK(near(repeated.value().back().score, 0.6));
    }

    // 3. 空文档计入N但不命中；未查询词参与文档范数
    {
        auto sparse = build({{DocumentId{0}, {{{"a", 1}}, 1}},
            {DocumentId{maximum}, {{{"a", 1}, {"b", 1}}, 2}},
            {DocumentId{10}, {{}, 0}}});
        auto ranked = rank_candidates(q(*pipeline, "a"), sparse, budget);
        CHECK(ranked);
        CHECK(ranked.value().size() == 2);
        CHECK(ranked.value()[0].document_id == DocumentId{0});
        CHECK(near(ranked.value()[0].score, 1.0));
        const double idf_a = 1.0 + std::log(4.0 / 3.0);
        const double idf_b = 1.0 + std::log(2.0);
        CHECK(near(ranked.value()[1].score, idf_a / std::sqrt(idf_a * idf_a + idf_b * idf_b)));
    }

    // 4. 预算检查：四项为0报 limits；C*T 超预算报 ranking.work
    {
        auto index = build({{DocumentId{0}, {{{"a", 1}}, 1}}, {DocumentId{99}, {{{"b", 1}}, 1}}});
        CHECK(fails(
            rank_candidates(q(*pipeline, "unknown"), index, {{0, 1, 1}, 1}), "ranking.limits"));
        CHECK(fails(
            rank_candidates(q(*pipeline, "unknown"), index, {{1, 0, 1}, 1}), "ranking.limits"));
        CHECK(fails(
            rank_candidates(q(*pipeline, "unknown"), index, {{1, 1, 0}, 1}), "ranking.limits"));
        CHECK(fails(
            rank_candidates(q(*pipeline, "unknown"), index, {{1, 1, 1}, 0}), "ranking.limits"));

        auto query = q(*pipeline, "a b");
        // 两候选、两已知词 → 至少需要 4 个评分组合
        CHECK(fails(rank_candidates(query, index, {{2, 2, 2}, 3}), "ranking.work"));
        auto ok = rank_candidates(query, index, {{2, 2, 2}, 4});
        CHECK(ok && ok.value().size() == 2);
    }

    // 5. 结果拥有存储
    {
        auto result = [] {
            auto p = make_pipeline();
            auto index = build({{DocumentId{7}, {{{"a", 1}}, 1}}});
            auto query = q(*p, "a");
            return rank_candidates(query, index, {{1, 1, 1}, 1}).value();
        }();
        CHECK(result.size() == 1 && result[0].document_id == DocumentId{7});
    }

    std::cout << "ok\n";
    return 0;
}
