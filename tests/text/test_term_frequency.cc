/*
 * PROJECT : FINCH
 * FILE    : test_term_frequency.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <string>

#include <finch/text/term_frequency.hpp>

using finch::text::analyze_tokens;
using finch::text::FrequencyTable;
using finch::text::StopWordLimits;
using finch::text::StopWords;
using finch::text::TokenAnalysisLimits;
using finch::text::TokenSequence;

namespace {
const StopWordLimits stop_limits{10000, 1000, 1000, 10000};
const TokenAnalysisLimits generous{1000, 10000, 1000, 1000, 10000, 1000, 10000};

// 断言分析失败且context等于给定值
bool fails(const TokenSequence &input,
    const StopWords &stops,
    TokenAnalysisLimits limits,
    std::string_view context) {
    auto result = analyze_tokens(input, stops, limits);
    return !result && result.error().context == context;
}
} // namespace

int main() {
    auto stops = StopWords::parse({"the\n的\n"}, stop_limits);
    auto none = StopWords::parse({}, stop_limits);
    CHECK(stops && none);

    // 1. 过滤停用词，保留重复和原始大小写，词频与手算一致
    {
        const TokenSequence input{"the", "中国", "中国", "的", "a1", "THE"};
        auto analysis = analyze_tokens(input, stops.value(), generous);
        CHECK(analysis);
        CHECK(analysis.value().tokens == TokenSequence({"中国", "中国", "a1", "THE"}));
        const FrequencyTable wanted{{"THE", 1}, {"a1", 1}, {"中国", 2}};
        CHECK(analysis.value().tf.terms == wanted);
        CHECK(analysis.value().tf.total_tokens == 4);
        CHECK(input == TokenSequence({"the", "中国", "中国", "的", "a1", "THE"})); // 输入不变
    }

    // 2. 全部被过滤、空输入
    {
        auto all = analyze_tokens({"the", "的"}, stops.value(), generous);
        CHECK(all && all.value().tokens.empty() && all.value().tf.terms.empty());
        CHECK(all.value().tf.total_tokens == 0);

        auto nil = analyze_tokens({}, none.value(), generous);
        CHECK(nil && nil.value().tokens.empty());
    }

    // 3. 不隐式规范化：停用词里只有the，THE保留
    {
        auto result = analyze_tokens({"the", "THE"}, stops.value(), generous);
        CHECK(result && result.value().tokens == TokenSequence({"THE"}));
    }

    // 4. 结果拥有存储，输入被清空后仍然有效
    {
        TokenSequence borrowed{"keep", "keep"};
        auto result = analyze_tokens(borrowed, none.value(), generous);
        borrowed.clear();
        CHECK(result && result.value().tf.terms.at("keep") == 2);
    }

    // 5. 非法token：编码、NUL、空词、含空白
    CHECK(fails({std::string("\xff", 1)}, none.value(), generous, "frequency.utf8"));
    CHECK(fails({std::string("a\0b", 3)}, none.value(), generous, "frequency.nul"));
    for (const char *word : {"",
             "a b",
             "a\tb",
             "a\xe3\x80\x80"
             "b"}) {
        CHECK(fails({word}, none.value(), generous, "frequency.token"));
    }

    // 6. 预算：七项为零报limits
    CHECK(fails({}, none.value(), {0, 1, 1, 1, 1, 1, 1}, "frequency.limits"));
    CHECK(fails({}, none.value(), {1, 0, 1, 1, 1, 1, 1}, "frequency.limits"));
    CHECK(fails({}, none.value(), {1, 1, 0, 1, 1, 1, 1}, "frequency.limits"));
    CHECK(fails({}, none.value(), {1, 1, 1, 0, 1, 1, 1}, "frequency.limits"));
    CHECK(fails({}, none.value(), {1, 1, 1, 1, 0, 1, 1}, "frequency.limits"));
    CHECK(fails({}, none.value(), {1, 1, 1, 1, 1, 0, 1}, "frequency.limits"));
    CHECK(fails({}, none.value(), {1, 1, 1, 1, 1, 1, 0}, "frequency.limits"));

    // 7. 预算：等于上限合法，少一则对应失败
    {
        // 三个token：中国(6字节)、a(1)、中国(6)，合计13字节、2个不重复词、7字节词键
        const TokenSequence boundary{"中国", "a", "中国"};
        const TokenAnalysisLimits exact{3, 13, 6, 3, 13, 2, 7};
        CHECK(analyze_tokens(boundary, none.value(), exact));

        auto l = exact;
        --l.max_input_tokens;
        CHECK(fails(boundary, none.value(), l, "frequency.input_tokens"));
        l = exact;
        --l.max_input_bytes;
        CHECK(fails(boundary, none.value(), l, "frequency.input_bytes"));
        l = exact;
        --l.max_token_bytes;
        CHECK(fails(boundary, none.value(), l, "frequency.token_bytes"));
        l = exact;
        --l.max_output_tokens;
        CHECK(fails(boundary, none.value(), l, "frequency.output_tokens"));
        l = exact;
        --l.max_output_bytes;
        CHECK(fails(boundary, none.value(), l, "frequency.output_bytes"));
        l = exact;
        --l.max_distinct_terms;
        CHECK(fails(boundary, none.value(), l, "frequency.distinct_terms"));
        l = exact;
        --l.max_vocabulary_bytes;
        CHECK(fails(boundary, none.value(), l, "frequency.vocabulary_bytes"));
    }

    std::cout << "ok\n";
    return 0;
}
