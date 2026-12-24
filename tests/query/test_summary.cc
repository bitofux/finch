/*
 * PROJECT : FINCH
 * FILE    : test_summary.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <finch/base/result.hpp>
#include <finch/query/query.hpp>
#include <finch/query/summary.hpp>
#include <finch/text/stop_words.hpp>
#include <finch/text/text_pipeline.hpp>
#include <finch/text/tokenizer.hpp>

using finch::base::Result;
using finch::query::make_summary;
using finch::query::Query;
using finch::query::QueryLimits;
using finch::query::QueryMode;
using finch::query::SummaryLimits;
using finch::query::SummaryOptions;
using finch::text::StopWords;
using finch::text::TextPipeline;
using finch::text::TextPipelineLimits;
using finch::text::Tokenizer;
using finch::text::TokenizationLimits;
using finch::text::TokenSequence;

namespace {
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();

const TextPipelineLimits text_limits{{100000, 100000},
    {100000, 1000, 10000, 100000},
    {1000, 100000, 10000, 1000, 100000, 1000, 100000}};
const QueryLimits query_limits{text_limits, 100};
const SummaryLimits plenty{10000, 100, 10000, 1000000, 1000};

// 测试用分词器：按 '|' 切出词键，便于手写中文、emoji 等词
class BarTokenizer final : public Tokenizer {
public:
    Result<TokenSequence> tokenize(
        std::string_view input, const TokenizationLimits &limits) const override {
        using Output = Result<TokenSequence>;
        if (limits.max_input_bytes == 0 || limits.max_tokens == 0 || limits.max_token_bytes == 0
            || limits.max_output_bytes == 0) {
            return Output::failure({"test budget must be positive", "tokenizer.limits"});
        }
        TokenSequence tokens;
        std::uint64_t bytes = 0;
        std::size_t start = 0;
        while (start < input.size()) {
            const auto bar = input.find('|', start);
            const auto end = bar == input.npos ? input.size() : bar;
            if (end > start) {
                const auto word = input.substr(start, end - start);
                if (word.size() > limits.max_token_bytes
                    || word.size() > limits.max_output_bytes - bytes
                    || tokens.size() >= limits.max_tokens) {
                    return Output::failure({"test token limit exceeded", "tokenizer.tokens"});
                }
                tokens.emplace_back(word);
                bytes += static_cast<std::uint64_t>(word.size());
            }
            if (bar == input.npos) {
                break;
            }
            start = bar + 1;
        }
        return Output::success(std::move(tokens));
    }
};

std::unique_ptr<TextPipeline> make_pipeline() {
    auto stops = StopWords::parse({}, {100, 10, 10, 100});
    CHECK(stops);
    auto pipeline =
        TextPipeline::create(std::make_unique<BarTokenizer>(), std::move(stops).value());
    CHECK(pipeline);
    return std::move(pipeline).value();
}

Query summary_query(const TextPipeline &pipeline,
    std::string_view words,
    std::uint64_t k = 1,
    QueryMode mode = QueryMode::any) {
    auto result = Query::from_text(words, pipeline, {mode, k}, query_limits);
    CHECK(result);
    return std::move(result).value();
}

// 断言摘要文本、偏移、元数据与原文切片一致
bool sample(const TextPipeline &pipeline,
    std::string_view words,
    std::string_view body,
    SummaryOptions options,
    std::string_view expected,
    std::uint64_t offset,
    bool matched,
    bool before,
    bool after) {
    auto input = summary_query(pipeline, words);
    auto result = make_summary(input, body, options, plenty);
    if (!result) {
        return false;
    }
    const auto &s = result.value();
    return s.text == expected && s.source_byte_offset == offset && s.matched == matched
           && s.truncated_before == before && s.truncated_after == after
           && body.substr(static_cast<std::size_t>(s.source_byte_offset), s.text.size()) == s.text;
}

// 断言失败且context等于给定值
bool fails(const Result<finch::query::Summary> &result, std::string_view context) {
    return !result && result.error().context == context;
}
} // namespace

int main() {
    auto pipeline = make_pipeline();

    // 1. 手写窗口、命中、截断标志
    CHECK(sample(*pipeline, "red", "0123Red tail", {5, 1}, "3Red ", 3, true, true, true));
    CHECK(sample(*pipeline, "red|blue", "zz BLUE aa RED", {4, 0}, "BLUE", 3, true, true, true));
    CHECK(sample(*pipeline, "red", "012345red", {5, 1}, "45red", 4, true, true, false));
    CHECK(sample(*pipeline, "red", "中国😀RED尾巴", {5, 1}, "😀RED尾", 6, true, true, true));
    CHECK(sample(*pipeline, "中国", "头中国尾", {2, 0}, "中国", 3, true, true, true));
    CHECK(sample(*pipeline, "中国", "头中国尾", {1, 0}, "中", 3, true, true, true));
    CHECK(sample(*pipeline, "z", "ABC中国😀尾巴", {3, 1}, "ABC", 0, false, false, true));
    CHECK(sample(*pipeline, "x", "", {3, 1}, "", 0, false, false, false));
    CHECK(sample(*pipeline, "x", " \t\n ", {3, 1}, " \t\n", 0, false, false, true));
    CHECK(sample(*pipeline, "he", "the", {2, 0}, "he", 1, true, true, false));
    CHECK(sample(*pipeline, "aa|aaa", "zaaaa", {3, 0}, "aaa", 1, true, true, true));
    CHECK(sample(*pipeline, "abc", "ABC", {20, 10}, "ABC", 0, true, false, false));
    // 分解形式不匹配合成形式：不做 NFC
    CHECK(sample(*pipeline, "\xc3\xa9", "e\xcc\x81", {2, 0}, "e\xcc\x81", 0, false, false, false));
    CHECK(sample(
        *pipeline, "\xc3\xa9", "\xc3\x89\xc3\xa9", {1, 0}, "\xc3\xa9", 2, true, true, false));
    CHECK(sample(*pipeline, "😀", "中😀尾", {1, 0}, "😀", 3, true, true, true));
    CHECK(sample(*pipeline, "x", "\xef\xbb\xbfX", {1, 0}, "X", 3, true, true, false));

    // 2. 五项预算为0
    const auto q = summary_query(*pipeline, "a|bc|a");
    for (int i = 0; i < 5; ++i) {
        auto limits = plenty;
        switch (i) {
            case 0:
                limits.max_content_bytes = 0;
                break;
            case 1:
                limits.max_query_terms = 0;
                break;
            case 2:
                limits.max_query_bytes = 0;
                break;
            case 3:
                limits.max_match_pairs = 0;
                break;
            default:
                limits.max_window_scalars = 0;
                break;
        }
        CHECK(fails(make_summary(q, "", {1, 0}, limits), "summary.limits"));
    }

    // 3. 选项校验
    CHECK(fails(make_summary(q, "", {0, 0}, plenty), "summary.options"));
    CHECK(fails(make_summary(q, "", {1, 1}, plenty), "summary.options"));
    CHECK(fails(make_summary(q, "", {1001, 0}, plenty), "summary.options"));
    CHECK(fails(make_summary(q, "", {1, maximum}, plenty), "summary.options"));

    // 4. 正文预算与查询预算边界
    {
        auto limits = plenty;
        limits.max_content_bytes = 2;
        CHECK(fails(make_summary(q, "中", {1, 0}, limits), "summary.content_bytes"));
        limits.max_content_bytes = 3;
        auto ok = make_summary(q, "中", {1, 0}, limits);
        CHECK(ok && ok.value().text == "中");

        limits = plenty;
        limits.max_query_terms = 1;
        CHECK(fails(make_summary(q, "", {1, 0}, limits), "summary.query_terms"));
        limits.max_query_terms = 2;
        limits.max_query_bytes = 2;
        CHECK(fails(make_summary(q, "", {1, 0}, limits), "summary.query_bytes"));
        limits.max_query_bytes = 3;
        limits.max_match_pairs = 6;
        auto exact = make_summary(q, "ab", {1, 0}, limits);
        CHECK(exact && exact.value().text == "a");
        limits.max_match_pairs = 5;
        CHECK(fails(make_summary(q, "ab", {1, 0}, limits), "summary.work"));
        CHECK(fails(make_summary(q, "zz", {1, 0}, limits), "summary.work"));
        auto empty = make_summary(q, "", {1, 0}, limits);
        CHECK(empty && empty.value().text.empty());
    }

    // 5. 非法 UTF-8 和 NUL；诊断带出错字节偏移
    {
        for (const auto &bad : std::vector<std::string>{std::string("\xc0\xaf", 2),
                 std::string("\xed\xa0\x80", 3),
                 std::string("\xf4\x90\x80\x80", 4),
                 std::string("\xf0\x9f\x98", 3),
                 std::string("\x80", 1),
                 std::string("\xff", 1),
                 std::string("\xe2"
                             "A",
                     2)}) {
            auto result = make_summary(q, "a" + bad, {1, 0}, plenty);
            CHECK(fails(result, "summary.utf8"));
            CHECK(!result && result.error().message.find("1") != std::string::npos);
        }
        auto nul = make_summary(q, std::string("a\0z", 3), {1, 0}, plenty);
        CHECK(fails(nul, "summary.nul"));
        CHECK(!nul && nul.error().message.find("1") != std::string::npos);
        CHECK(fails(make_summary(q, std::string("\0\xff", 2), {1, 0}, plenty), "summary.utf8"));
        CHECK(fails(make_summary(q, std::string("\xff", 1), {0, 0}, plenty), "summary.options"));

        auto limits = plenty;
        limits.max_content_bytes = 1;
        CHECK(fails(
            make_summary(q, std::string("a\xff", 2), {1, 0}, limits), "summary.content_bytes"));
        auto largest = make_summary(q, "\xf4\x8f\xbf\xbf", {1, 0}, plenty);
        CHECK(largest && largest.value().text.size() == 4);
    }

    // 6. 移动后的 Query 拒绝；模式和 k 不影响最早命中
    {
        auto moved = summary_query(*pipeline, "a");
        auto owner = std::move(moved);
        CHECK(fails(make_summary(moved, "", {1, 0}, plenty), "summary.query"));
        auto ok = make_summary(owner, "A", {1, 0}, plenty);
        CHECK(ok && ok.value().matched);

        for (const auto mode : {QueryMode::all, QueryMode::any}) {
            auto input = summary_query(*pipeline, "a|bc|a", 100, mode);
            auto result = make_summary(input, "bc a", {2, 0}, plenty);
            CHECK(result && result.value().text == "bc");
        }
    }

    // 7. 结果拥有存储；巨大选项不溢出
    {
        auto owned = [] {
            auto p = make_pipeline();
            auto input = summary_query(*p, "red");
            return make_summary(input, "中RED尾", {3, 0}, plenty).value();
        }();
        auto copy = owned;
        copy.text.clear();
        CHECK(owned.text == "RED" && owned.source_byte_offset == 3 && copy.text.empty());

        const SummaryLimits wide{maximum, maximum, maximum, maximum, maximum};
        auto huge = make_summary(q, "abc", {maximum, maximum - 1}, wide);
        CHECK(huge && huge.value().text == "abc" && huge.value().matched
              && !huge.value().truncated_after);
    }

    std::cout << "ok\n";
    return 0;
}
