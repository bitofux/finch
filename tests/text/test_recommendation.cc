/*
 * PROJECT : FINCH
 * FILE    : test_recommendation.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 
 */
#include "support/check.hpp"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <finch/text/term_frequency.hpp>

using finch::base::Result;
using finch::text::accumulate_recommendation;
using finch::text::accumulate_recommendation_batch;
using finch::text::analyze_tokens;
using finch::text::DocumentTermFrequencies;
using finch::text::FrequencyTable;
using finch::text::RecommendationFrequencies;
using finch::text::RecommendationLimits;
using finch::text::StopWordLimits;
using finch::text::StopWords;
using finch::text::TokenAnalysisLimits;
using finch::text::TokenSequence;

namespace {
const StopWordLimits stop_limits{10000, 1000, 1000, 10000};
const TokenAnalysisLimits token_limits{1000, 10000, 1000, 1000, 10000, 1000, 10000};
const RecommendationLimits rec_limits{1000, 1000, 1000, 10000, 10000};

// 断言失败且context等于给定值
template <typename T>
bool fails(const Result<T> &result, std::string_view context) {
    return !result && result.error().context == context;
}
} // namespace

int main() {
    auto stops = StopWords::parse({"the\n的\n"}, stop_limits);
    CHECK(stops);

    // 1. 把一份单文档TF累计进空表
    auto analysis =
        analyze_tokens({"the", "中国", "中国", "的", "a1", "THE"}, stops.value(), token_limits);
    CHECK(analysis);
    const FrequencyTable wanted{{"THE", 1}, {"a1", 1}, {"中国", 2}};
    CHECK(analysis.value().tf.terms == wanted);
    CHECK(analysis.value().tf.total_tokens == 4);

    auto first = accumulate_recommendation({}, analysis.value().tf, rec_limits);
    CHECK(first);
    CHECK(first.value().terms == wanted);
    CHECK(first.value().documents == 1);
    CHECK(first.value().total_tokens == 4);

    // 2. 再次累计同一篇：次数累加，文档次数加一，不隐式去重
    auto again = accumulate_recommendation(first.value(), analysis.value().tf, rec_limits);
    CHECK(again);
    CHECK(again.value().terms == FrequencyTable({{"THE", 2}, {"a1", 2}, {"中国", 4}}));
    CHECK(again.value().documents == 2);
    CHECK(again.value().total_tokens == 8);

    // 3. 空文档也计一次documents，但不增加词频和total_tokens
    auto plus_empty = accumulate_recommendation(again.value(), {}, rec_limits);
    CHECK(plus_empty);
    CHECK(plus_empty.value().documents == 3);
    CHECK(plus_empty.value().total_tokens == 8);
    CHECK(plus_empty.value().terms == again.value().terms);

    // 4. 批量累计：重复交付和空篇计数都保留，且不修改输入
    {
        std::vector<DocumentTermFrequencies> batch{
            {{{"a", 1}, {"中国", 2}}, 3}, {}, {{{"a", 1}, {"中国", 2}}, 3}, {{{"b", 3}}, 3}};
        auto batched = accumulate_recommendation_batch(batch, rec_limits);
        CHECK(batched);
        CHECK(batched.value().terms == FrequencyTable({{"a", 2}, {"b", 3}, {"中国", 4}}));
        CHECK(batched.value().documents == 4);
        CHECK(batched.value().total_tokens == 9);
        CHECK(batch[0].terms == FrequencyTable({{"a", 1}, {"中国", 2}}));
        CHECK(batch[1].terms.empty());

        auto empty_batch = accumulate_recommendation_batch({}, rec_limits);
        CHECK(empty_batch);
        CHECK(empty_batch.value().terms.empty());
        CHECK(empty_batch.value().documents == 0);
        CHECK(empty_batch.value().total_tokens == 0);
    }

    // 5. 各项预算等于上限合法
    {
        std::vector<DocumentTermFrequencies> batch{{{{"a", 2}}, 2}, {}, {{{"a", 3}}, 3}};
        CHECK(accumulate_recommendation_batch(batch, {3, 1, 1, 1, 5}));

        const DocumentTermFrequencies doc{{{"a", 1}, {"中国", 2}}, 3};
        CHECK(accumulate_recommendation({}, doc, {1, 2, 6, 7, 3}));
    }

    // 6. 已有累计表非法：documents为0但表非空
    {
        RecommendationFrequencies bad;
        bad.terms = {{"a", 1}};
        bad.total_tokens = 1;
        bad.documents = 0;
        auto result = accumulate_recommendation(bad, {}, rec_limits);
        CHECK(fails(result, "recommendation.table"));
    }

    // 7. 各项预算失败
    {
        // distinct_terms
        std::vector<DocumentTermFrequencies> distinct{{{{"a", 1}}, 1}, {{{"b", 1}}, 1}};
        CHECK(fails(accumulate_recommendation_batch(distinct, {2, 1, 1, 2, 2}),
            "recommendation.distinct_terms"));
        // vocabulary_bytes
        CHECK(fails(accumulate_recommendation_batch(distinct, {2, 2, 1, 1, 2}),
            "recommendation.vocabulary_bytes"));
        // documents
        std::vector<DocumentTermFrequencies> two_docs{{{{"a", 1}}, 1}, {}};
        CHECK(fails(accumulate_recommendation_batch(two_docs, {1, 1, 1, 1, 1}),
            "recommendation.documents"));
        // total_tokens
        std::vector<DocumentTermFrequencies> two_tokens{{{{"a", 1}}, 1}, {{{"a", 1}}, 1}};
        CHECK(fails(accumulate_recommendation_batch(two_tokens, {2, 1, 1, 1, 1}),
            "recommendation.total_tokens"));
        // utf8
        std::vector<DocumentTermFrequencies> bad_utf8{
            {{{std::string("\xff", 1), 1}}, 1}, {{{"b", 1}}, 1}};
        CHECK(fails(
            accumulate_recommendation_batch(bad_utf8, {1, 1, 1, 1, 1}), "recommendation.utf8"));
        // 表自洽：次数之和与total_tokens不一致
        std::vector<DocumentTermFrequencies> mismatch{{{{"a", 1}}, 2}};
        CHECK(fails(accumulate_recommendation_batch(mismatch, rec_limits), "recommendation.table"));
        // 词频为0
        std::vector<DocumentTermFrequencies> zero_freq{{{{"a", 0}}, 0}};
        CHECK(
            fails(accumulate_recommendation_batch(zero_freq, rec_limits), "recommendation.table"));
        // 空词键
        std::vector<DocumentTermFrequencies> empty_word{{{{"", 1}}, 1}};
        CHECK(
            fails(accumulate_recommendation_batch(empty_word, rec_limits), "recommendation.term"));
        // 含空白的词键
        std::vector<DocumentTermFrequencies> spaced{{{{"a b", 1}}, 1}};
        CHECK(fails(accumulate_recommendation_batch(spaced, rec_limits), "recommendation.term"));
        // 至少一项预算为0
        CHECK(fails(accumulate_recommendation_batch({}, {0, 1, 1, 1, 1}), "recommendation.limits"));
        CHECK(fails(accumulate_recommendation({}, {}, {1, 0, 1, 1, 1}), "recommendation.limits"));
    }

    // 8. 累计溢出与失败不修改输入
    {
        using U64 = std::uint64_t;
        const U64 maximum = std::numeric_limits<U64>::max();
        const RecommendationLimits wide{maximum, 100, 100, 1000, maximum};
        std::vector<DocumentTermFrequencies> overflow{{{{"a", maximum}}, maximum}, {{{"a", 1}}, 1}};
        CHECK(fails(accumulate_recommendation_batch(overflow, wide), "recommendation.overflow"));

        RecommendationFrequencies big{{{"a", maximum}}, maximum, 1};
        CHECK(fails(
            accumulate_recommendation(big, {{{"a", 1}}, 1}, wide), "recommendation.overflow"));
        CHECK(big.terms.at("a") == maximum);
        CHECK(big.total_tokens == maximum);
        CHECK(big.documents == 1);

        auto exactly = accumulate_recommendation({}, {{{"a", maximum}}, maximum}, wide);
        CHECK(exactly && exactly.value().total_tokens == maximum);
    }

    std::cout << "ok\n";
    return 0;
}
