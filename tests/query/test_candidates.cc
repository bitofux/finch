/*
 * PROJECT : FINCH
 * FILE    : test_candidates.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <finch/index/inverted_index.hpp>
#include <finch/query/candidates.hpp>
#include <finch/query/query.hpp>
#include <finch/text/english_tokenizer.hpp>
#include <finch/text/text_pipeline.hpp>

using finch::base::DocumentId;
using finch::base::Result;
using finch::index::IndexDocument;
using finch::index::InvertedIndex;
using finch::index::InvertedIndexLimits;
using finch::query::CandidateDocuments;
using finch::query::CandidateLimits;
using finch::query::collect_candidates;
using finch::query::Query;
using finch::query::QueryLimits;
using finch::query::QueryMode;
using finch::text::EnglishTokenizer;
using finch::text::StopWords;
using finch::text::TextPipeline;
using finch::text::TextPipelineLimits;

namespace {
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();

const TextPipelineLimits text_limits{
    {1000, 1000}, {1000, 100, 100, 1000}, {100, 1000, 100, 100, 1000, 100, 1000}};
const QueryLimits query_limits{text_limits, 100};

InvertedIndexLimits index_limits() {
    return {{1000, 10000, 100, 1000, 10000}, 100, 10000, 100000, 100};
}

// 创建英文管线（无停用词）
std::unique_ptr<TextPipeline> make_pipeline() {
    auto stops = StopWords::parse({}, {100, 10, 10, 100});
    CHECK(stops);
    auto pipeline =
        TextPipeline::create(std::make_unique<EnglishTokenizer>(), std::move(stops).value());
    CHECK(pipeline);
    return std::move(pipeline).value();
}

// 构造把查询文本变成 Query 的辅助函数
Query q(const TextPipeline &pipeline, std::string_view text, QueryMode mode = QueryMode::any) {
    auto result = Query::from_text(text, pipeline, {mode, 1}, query_limits);
    CHECK(result);
    return std::move(result).value();
}

CandidateDocuments ids(std::initializer_list<std::uint64_t> values) {
    CandidateDocuments result;
    for (const auto value : values) {
        result.push_back(DocumentId{value});
    }
    return result;
}

template <typename T>
bool fails(const Result<T> &result, std::string_view context) {
    return !result && result.error().context == context;
}
} // namespace

int main() {
    auto pipeline = make_pipeline();

    // 测试索引：a={0,5}，b={5,MAX}，c={99,MAX}，空文档 10
    const std::vector<IndexDocument> input{{DocumentId{maximum}, {{{"b", 9}, {"c", 1}}, 10}},
        {DocumentId{5}, {{{"a", 1}, {"b", 2}}, 3}},
        {DocumentId{0}, {{{"a", 7}}, 7}},
        {DocumentId{99}, {{{"c", 1}}, 1}},
        {DocumentId{10}, {{}, 0}}};
    auto built = InvertedIndex::build(input, index_limits());
    CHECK(built);
    const auto &index = built.value();
    const CandidateLimits budget{100, 1000, 100};

    // 1. 单词命中和重复词只算一个约束
    for (const auto mode : {QueryMode::all, QueryMode::any}) {
        auto result = collect_candidates(q(*pipeline, "a", mode), index, budget);
        CHECK(result && result.value() == ids({0, 5}));

        auto repeated = collect_candidates(q(*pipeline, "a a A", mode), index, {1, 2, 2});
        CHECK(repeated && repeated.value() == ids({0, 5}));

        auto unknown = collect_candidates(q(*pipeline, "unknown", mode), index, {1, 1, 1});
        CHECK(unknown && unknown.value().empty());
    }

    // 2. OR：并集，按 DocumentId 递增，top_k 不截断
    {
        auto result = collect_candidates(q(*pipeline, "b a"), index, {2, 4, 3});
        CHECK(result && result.value() == ids({0, 5, maximum}));

        auto three = collect_candidates(q(*pipeline, "c b a"), index, {3, 6, 4});
        CHECK(three && three.value() == ids({0, 5, 99, maximum}));

        auto with_unknown = collect_candidates(q(*pipeline, "a unknown"), index, {2, 2, 2});
        CHECK(with_unknown && with_unknown.value() == ids({0, 5}));
    }

    // 3. AND：交集
    {
        auto both = collect_candidates(q(*pipeline, "a b", QueryMode::all), index, {2, 4, 1});
        CHECK(both && both.value() == ids({5}));

        auto disjoint = collect_candidates(q(*pipeline, "a c", QueryMode::all), index, {2, 4, 1});
        CHECK(disjoint && disjoint.value().empty());

        auto three = collect_candidates(q(*pipeline, "a b c", QueryMode::all), index, {3, 6, 1});
        CHECK(three && three.value().empty());

        auto with_unknown =
            collect_candidates(q(*pipeline, "a unknown", QueryMode::all), index, {2, 2, 1});
        CHECK(with_unknown && with_unknown.value().empty());
    }

    // 4. 预算检查：AND 因未知或不相交结果为空也不能绕过 Posting 预算
    {
        CHECK(fails(collect_candidates(q(*pipeline, "a unknown", QueryMode::all), index, {2, 1, 1}),
            "candidate.postings"));
        CHECK(fails(collect_candidates(q(*pipeline, "a c", QueryMode::all), index, {2, 3, 1}),
            "candidate.postings"));
        CHECK(fails(collect_candidates(q(*pipeline, "b a"), index, {1, 4, 3}), "candidate.terms"));
        CHECK(
            fails(collect_candidates(q(*pipeline, "b a"), index, {2, 3, 3}), "candidate.postings"));
        CHECK(fails(
            collect_candidates(q(*pipeline, "b a"), index, {2, 4, 2}), "candidate.documents"));

        CHECK(fails(collect_candidates(q(*pipeline, "b a"), index, {0, 1, 1}), "candidate.limits"));
        CHECK(fails(collect_candidates(q(*pipeline, "b a"), index, {1, 0, 1}), "candidate.limits"));
        CHECK(fails(collect_candidates(q(*pipeline, "b a"), index, {1, 1, 0}), "candidate.limits"));
    }

    // 5. 移动后的 Query 被拒绝；移动后目标仍然有效
    {
        auto source = q(*pipeline, "a");
        auto destination = std::move(source);
        CHECK(fails(collect_candidates(source, index, budget), "candidate.query"));
        CHECK(fails(collect_candidates(source, index, {}), "candidate.limits"));

        auto result = collect_candidates(destination, index, budget);
        CHECK(result && result.value() == ids({0, 5}));
    }

    // 6. 空索引返回空成功
    {
        auto empty = InvertedIndex::build({}, index_limits());
        CHECK(empty);
        auto result = collect_candidates(q(*pipeline, "b a"), empty.value(), budget);
        CHECK(result && result.value().empty());
    }

    // 7. 结果拥有存储，查询和索引销毁后仍有效
    {
        auto p = make_pipeline();
        auto result = collect_candidates(q(*p, "a"), index, budget);
        CHECK(result && result.value() == ids({0, 5}));
    }

    std::cout << "ok\n";
    return 0;
}
