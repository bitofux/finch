/*
 * PROJECT : FINCH
 * FILE    : test_top_k.cc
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

#include <finch/index/inverted_index.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/query/query.hpp>
#include <finch/query/ranking.hpp>
#include <finch/query/top_k.hpp>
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
using finch::query::rank_candidates;
using finch::query::rank_top_k;
using finch::query::RankingLimits;
using finch::query::TopKLimits;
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

Query q(const TextPipeline &pipeline,
    std::string_view text,
    std::uint64_t k = 1,
    QueryMode mode = QueryMode::any) {
    auto result = Query::from_text(text, pipeline, {mode, k}, query_limits);
    CHECK(result);
    return std::move(result).value();
}

template <typename T>
bool fails(const Result<T> &result, std::string_view context) {
    return !result && result.error().context == context;
}
} // namespace

int main() {
    auto pipeline = make_pipeline();
    const TopKLimits limits{{{100, 1000, 100}, 10000}, maximum};

    // 索引：doc7 只有 a（分数 1）；doc0 和 docMAX 都是 a:3 b:4（同分，ID0 在前）
    auto index = build({{DocumentId{maximum}, {{{"a", 3}, {"b", 4}}, 7}},
        {DocumentId{0}, {{{"a", 3}, {"b", 4}}, 7}},
        {DocumentId{7}, {{{"a", 1}}, 1}}});

    // 1. k 边界：等于候选数、大于候选数都不补齐；结果与完整排序前缀一致
    {
        auto full = rank_candidates(q(*pipeline, "a"), index, limits.ranking);
        CHECK(full && full.value().size() == 3);
        CHECK(full.value()[0].document_id == DocumentId{7} && full.value()[0].score == 1.0);
        CHECK(full.value()[1].document_id == DocumentId{0});
        CHECK(full.value()[2].document_id == DocumentId{maximum});
        CHECK(full.value()[1].score == full.value()[2].score);

        for (const std::uint64_t k :
            {std::uint64_t{1}, std::uint64_t{2}, std::uint64_t{3}, std::uint64_t{4}, maximum}) {
            auto result = rank_top_k(q(*pipeline, "a", k), index, limits);
            CHECK(result);
            const auto expected_size =
                k < 3 ? static_cast<std::size_t>(k) : static_cast<std::size_t>(3);
            CHECK(result.value().size() == expected_size);
            for (std::size_t i = 0; i < result.value().size(); ++i) {
                CHECK(result.value()[i].document_id == full.value()[i].document_id);
                CHECK(result.value()[i].score == full.value()[i].score);
            }
        }
    }

    // 2. top_k 预算边界和错误顺序
    {
        CHECK(fails(rank_top_k(q(*pipeline, "a", 2), index, {limits.ranking, 0}), "top_k.limits"));
        CHECK(fails(rank_top_k(q(*pipeline, "a", 3), index, {limits.ranking, 2}), "top_k.top_k"));
        CHECK(rank_top_k(q(*pipeline, "a", 2), index, {limits.ranking, 2}));
        CHECK(fails(rank_top_k(q(*pipeline, "a", 3), index, {{}, 2}), "top_k.top_k"));
        CHECK(fails(rank_top_k(q(*pipeline, "a"), index, {{}, 1}), "ranking.limits"));
    }

    // 3. 完整排序预算错误在截断前返回，错误文本与 rank_candidates 一致
    {
        const auto query = q(*pipeline, "a b", 1);
        const RankingLimits tight{{1, 1000, 100}, 10000};
        auto expected = rank_candidates(query, index, tight);
        auto actual = rank_top_k(query, index, {tight, maximum});
        CHECK(!expected && !actual);
        CHECK(expected.error().context == actual.error().context);
        CHECK(expected.error().message == actual.error().message);
    }

    // 4. 未知词：OR 忽略、AND 为空、全未知为空
    {
        auto unknown = rank_top_k(q(*pipeline, "unknown", maximum), index, limits);
        CHECK(unknown && unknown.value().empty());
        auto and_unknown = rank_top_k(q(*pipeline, "a unknown", 1, QueryMode::all), index, limits);
        CHECK(and_unknown && and_unknown.value().empty());
        auto or_unknown = rank_top_k(q(*pipeline, "a unknown unknown", 1), index, limits);
        CHECK(or_unknown && or_unknown.value().size() == 1);
        CHECK(or_unknown.value()[0].document_id == DocumentId{7});
    }

    // 5. 空索引、重复词改变排名、移动后 Query 拒绝
    {
        auto empty_index = build({});
        auto empty = rank_top_k(q(*pipeline, "a", 1), empty_index, limits);
        CHECK(empty && empty.value().empty());

        auto repeated = rank_top_k(q(*pipeline, "a a b b b b b", 1), index, limits);
        CHECK(repeated && repeated.value()[0].document_id == DocumentId{0});

        auto source = q(*pipeline, "a");
        auto destination = std::move(source);
        CHECK(fails(rank_top_k(source, index, limits), "candidate.query"));
        auto destination_result = rank_top_k(destination, index, limits);
        CHECK(destination_result && !destination_result.value().empty());
    }

    // 6. 结果拥有存储
    {
        auto result = [] {
            auto p = make_pipeline();
            auto local_index = build({{DocumentId{7}, {{{"a", 1}}, 1}}});
            auto query = q(*p, "a");
            return rank_top_k(query, local_index, {{{1, 1, 1}, 1}, 1}).value();
        }();
        CHECK(result.size() == 1 && result[0].document_id == DocumentId{7});
    }

    std::cout << "ok\n";
    return 0;
}
