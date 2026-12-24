/*
 * PROJECT : FINCH
 * FILE    : test_query.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 
 */

#include "finch/text/term_frequency.hpp"
#include "support/check.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <finch/query/query.hpp>
#include <finch/text/english_tokenizer.hpp>
#include <finch/text/text_pipeline.hpp>

using finch::base::Result;
using finch::query::Query;
using finch::query::QueryLimits;
using finch::query::QueryMode;
using finch::query::QueryOptions;
using finch::text::DocumentTermFrequencies;
using finch::text::EnglishTokenizer;
using finch::text::StopWords;
using finch::text::TextPipeline;
using finch::text::TextPipelineLimits;
using finch::text::FrequencyTable;

namespace {
const TextPipelineLimits text_limits{
    {1024, 1024}, {1024, 100, 100, 1024}, {100, 1024, 100, 100, 1024, 100, 1024}};

// 创建英文管线，停用词为the
std::unique_ptr<TextPipeline> make_pipeline() {
    auto stops = StopWords::parse({"the\n"}, {100, 10, 10, 100});
    CHECK(stops);
    auto pipeline =
        TextPipeline::create(std::make_unique<EnglishTokenizer>(), std::move(stops).value());
    CHECK(pipeline);
    return std::move(pipeline).value();
}

QueryLimits limits() {
    return {text_limits, 100};
}

// 断言失败且context等于给定值
template <typename T>
bool fails(const Result<T> &result, std::string_view context) {
    return !result && result.error().context == context;
}
} // namespace

int main() {
    auto pipeline = make_pipeline();

    // 1. 查询文本经过共享管线：规范化、分词、过滤停用词，得到查询词频
    {
        auto result = Query::from_text("THE Red red BLUE", *pipeline, {}, limits());
        CHECK(result);
        const Query &query = result.value();
        const FrequencyTable wanted{{"blue", 1}, {"red", 2}};
        CHECK(query.frequencies().terms == wanted);
        CHECK(query.frequencies().total_tokens == 3);
        CHECK(query.mode() == QueryMode::any);
        CHECK(query.top_k() == 10);
        CHECK(!query.empty());
    }

    // 2. 显式AND模式和top_k
    {
        auto result = Query::from_text("red blue", *pipeline, {QueryMode::all, 5}, limits());
        CHECK(result);
        CHECK(result.value().mode() == QueryMode::all);
        CHECK(result.value().top_k() == 5);
    }

    // 3. 选项校验：max_top_k为0、非法模式、top_k越界
    {
        CHECK(fails(Query::from_text("red", *pipeline, {}, {text_limits, 0}), "query.limits"));
        CHECK(fails(Query::from_text("red", *pipeline, {static_cast<QueryMode>(9), 1}, limits()),
            "query.mode"));
        CHECK(fails(
            Query::from_text("red", *pipeline, {QueryMode::any, 0}, limits()), "query.top_k"));
        CHECK(fails(
            Query::from_text("red", *pipeline, {QueryMode::any, 101}, limits()), "query.top_k"));
    }

    // 4. 空输入、全是停用词、只有分隔符都拒绝
    {
        CHECK(fails(Query::from_text("", *pipeline, {}, limits()), "query.empty"));
        CHECK(fails(Query::from_text("the THE", *pipeline, {}, limits()), "query.empty"));
        CHECK(fails(Query::from_text("  ,;! ", *pipeline, {}, limits()), "query.empty"));
    }

    // 5. 管线错误原样转发
    {
        CHECK(fails(Query::from_text("\xff", *pipeline, {}, limits()), "normalize.utf8"));
        CHECK(fails(
            Query::from_text(std::string("a\0b", 3), *pipeline, {}, limits()), "normalize.nul"));
    }

    // 6. 复制和移动：复制独立拥有；移动后源为空且仍可安全析构
    {
        auto result = Query::from_text("red red", *pipeline, {QueryMode::all, 3}, limits());
        CHECK(result);
        Query copy = result.value();
        CHECK(copy.frequencies().terms == result.value().frequencies().terms);

        Query moved = std::move(copy);
        CHECK(copy.empty());
        CHECK(copy.frequencies().total_tokens == 0);
        CHECK(copy.mode() == QueryMode::all); // 选项保持
        CHECK(moved.frequencies().terms.at("red") == 2);
    }

    std::cout << "ok\n";
    return 0;
}
