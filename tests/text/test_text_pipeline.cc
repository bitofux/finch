/*
 * PROJECT : FINCH
 * FILE    : test_text_pipeline.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

#include <finch/text/english_tokenizer.hpp>
#include <finch/text/text_pipeline.hpp>

using finch::text::EnglishTokenizer;
using finch::text::FrequencyTable;
using finch::text::StopWords;
using finch::text::TextPipeline;
using finch::text::TextPipelineLimits;
using finch::text::Tokenizer;
using finch::text::TokenSequence;
using finch::text::TokenizationLimits;

namespace {
// 各阶段都足够大的预算
const TextPipelineLimits broad{
    {4096, 4096}, {4096, 100, 100, 4096}, {100, 4096, 100, 100, 4096, 100, 4096}};

// 解析一个新的停用词集合；测试里直接假设解析成功
StopWords stops(std::string_view text = {}) {
    auto parsed = StopWords::parse({text}, {4096, 100, 100, 4096});
    CHECK(parsed);
    return std::move(parsed).value();
}

// 创建英文管线
std::unique_ptr<TextPipeline> english(std::string_view text = {}) {
    auto created = TextPipeline::create(std::make_unique<EnglishTokenizer>(), stops(text));
    CHECK(created);
    return std::move(created).value();
}

// 断言分析失败且context等于给定值
bool fails(const std::unique_ptr<TextPipeline> &pipeline,
    std::string_view input,
    const TextPipelineLimits &limits,
    std::string_view context) {
    auto result = pipeline->analyze(input, limits);
    return !result && result.error().context == context;
}
} // namespace

int main() {
    // 1. 类型约束：不能默认构造、复制或移动
    static_assert(!std::is_default_constructible_v<TextPipeline>);
    static_assert(!std::is_copy_constructible_v<TextPipeline>);
    static_assert(!std::is_move_constructible_v<TextPipeline>);

    // 2. 分词器为空时create失败
    CHECK(!TextPipeline::create(nullptr, stops()));

    // 3. 手写端到端结果：规范化 -> 分词 -> 过滤停用词 -> 词频
    {
        auto pipeline = english(" THE\r\nAND\n");
        const std::string raw = "　THE Red red\tAND blue42！ ";
        auto result = pipeline->analyze(raw, broad);
        CHECK(result);
        CHECK(result.value().tokens == TokenSequence({"red", "red", "blue42"}));
        const FrequencyTable wanted{{"red", 2}, {"blue42", 1}};
        CHECK(result.value().tf.terms == wanted && result.value().tf.total_tokens == 3);
        CHECK(raw == "　THE Red red\tAND blue42！ "); // 输入不变

        // 空输入、全空白、全被过滤、只有分隔符：都成功且为空
        for (std::string_view input : {"", "\r\n　\t", "THE and THE", "！！！中文"}) {
            auto empty = pipeline->analyze(input, broad);
            CHECK(empty && empty.value().tokens.empty() && empty.value().tf.terms.empty()
                  && empty.value().tf.total_tokens == 0);
        }

        // 非ASCII在规范化中保留，英文分词把它们当分隔符
        auto edges = pipeline->analyze("THE Café ΑΒ 中文 a1 DON'T foo_bar 3.14", broad);
        CHECK(edges
              && edges.value().tokens
                     == TokenSequence({"caf", "a1", "don", "t", "foo", "bar", "3", "14"}));
    }

    // 4. 三项阶段预算精确等于所需上限时合法
    //    "AA BB AA" 规范化前后都是 8 字节；3 个 token 共 6 字节，单个 2 字节；
    //    2 个不重复词共 4 字节键
    {
        auto pipeline = english();
        const TextPipelineLimits exact{{8, 8}, {8, 3, 2, 6}, {3, 6, 2, 3, 6, 2, 4}};
        auto result = pipeline->analyze("AA BB AA", exact);
        CHECK(result);
        CHECK(result.value().tokens == TokenSequence({"aa", "bb", "aa"}));
        CHECK(result.value().tf.terms == FrequencyTable({{"aa", 2}, {"bb", 1}}));

        // 任意一项少一都失败，并保留该阶段自己的 context
        auto l = exact;
        --l.normalization.max_input_bytes;
        CHECK(fails(pipeline, "AA BB AA", l, "normalize.input_bytes"));
        l = exact;
        --l.normalization.max_output_bytes;
        CHECK(fails(pipeline, "AA BB AA", l, "normalize.output_bytes"));
        l = exact;
        --l.tokenization.max_input_bytes;
        CHECK(fails(pipeline, "AA BB AA", l, "tokenizer.input_bytes"));
        l = exact;
        --l.tokenization.max_tokens;
        CHECK(fails(pipeline, "AA BB AA", l, "tokenizer.tokens"));
        l = exact;
        --l.tokenization.max_output_bytes;
        CHECK(fails(pipeline, "AA BB AA", l, "tokenizer.output_bytes"));
        l = exact;
        --l.analysis.max_output_tokens;
        CHECK(fails(pipeline, "AA BB AA", l, "frequency.output_tokens"));
        l = exact;
        --l.analysis.max_distinct_terms;
        CHECK(fails(pipeline, "AA BB AA", l, "frequency.distinct_terms"));
        l = exact;
        --l.analysis.max_vocabulary_bytes;
        CHECK(fails(pipeline, "AA BB AA", l, "frequency.vocabulary_bytes"));
    }

    // 5. 任何阶段预算为0时先报pipeline.limits，即使输入本身非法
    {
        auto pipeline = english();
        auto zero_normalize = broad;
        zero_normalize.normalization.max_output_bytes = 0;
        CHECK(fails(pipeline, "\xff", zero_normalize, "pipeline.limits"));

        auto zero_tokenizer = broad;
        zero_tokenizer.tokenization.max_tokens = 0;
        CHECK(fails(pipeline, "\xff", zero_tokenizer, "pipeline.limits"));

        auto zero_analysis = broad;
        zero_analysis.analysis.max_distinct_terms = 0;
        CHECK(fails(pipeline, "", zero_analysis, "pipeline.limits"));
    }

    // 6. 规范化失败时不调用分词器，诊断原样转发
    {
        struct RecordingTokenizer final : Tokenizer {
            int *calls;
            std::string *seen;

            explicit RecordingTokenizer(int &count, std::string &input)
                : calls(&count), seen(&input) {}

            finch::base::Result<TokenSequence> tokenize(
                std::string_view input, const TokenizationLimits &limits) const override {
                ++*calls;
                *seen = input;
                return finch::base::Result<TokenSequence>::success(
                    EnglishTokenizer{}.tokenize(input, limits).value());
            }
        };

        int calls = 0;
        std::string seen;
        auto created =
            TextPipeline::create(std::make_unique<RecordingTokenizer>(calls, seen), stops());
        CHECK(created);
        auto pipeline = std::move(created).value();

        // 传入的一定是规范化后的文本，而不是原文
        auto ok = pipeline->analyze("  A\tＢ　C  ", broad);
        CHECK(ok && calls == 1 && seen == "a Ｂ c");

        // 坏UTF-8在规范化阶段就失败，分词器不会被调用
        const int before = calls;
        CHECK(fails(pipeline, "\xff", broad, "normalize.utf8"));
        CHECK(calls == before);
        CHECK(fails(pipeline, std::string("a\0b", 3), broad, "normalize.nul"));
        CHECK(calls == before);
    }

    // 7. 分词器的失败也原样转发
    {
        struct FailingTokenizer final : Tokenizer {
            finch::base::Result<TokenSequence> tokenize(
                std::string_view, const TokenizationLimits &) const override {
                return finch::base::Result<TokenSequence>::failure(
                    {"custom failure", "test.tokenizer"});
            }
        };

        auto created = TextPipeline::create(std::make_unique<FailingTokenizer>(), stops());
        CHECK(created);
        auto pipeline = std::move(created).value();
        auto result = pipeline->analyze("text", broad);
        CHECK(!result);
        CHECK(result.error().context == "test.tokenizer");
        CHECK(result.error().message == "custom failure");
    }

    // 8. 结果拥有存储，管线和输入销毁后仍有效；分词器被正确销毁
    {
        struct CountingTokenizer final : Tokenizer {
            int *destroyed;

            explicit CountingTokenizer(int &count) : destroyed(&count) {}

            ~CountingTokenizer() noexcept override {
                ++*destroyed;
            }

            finch::base::Result<TokenSequence> tokenize(
                std::string_view input, const TokenizationLimits &limits) const override {
                return EnglishTokenizer{}.tokenize(input, limits);
            }
        };

        int destroyed = 0;
        finch::text::TokenAnalysis kept;
        bool ok = false;
        {
            auto created =
                TextPipeline::create(std::make_unique<CountingTokenizer>(destroyed), stops());
            CHECK(created);
            auto pipeline = std::move(created).value();
            std::string temporary = "Keep KEEP";
            auto result = pipeline->analyze(temporary, broad);
            CHECK(result);
            kept = std::move(result).value();
            temporary.clear();
        }
        CHECK(destroyed == 1);
        CHECK(kept.tokens == TokenSequence({"keep", "keep"}));
        CHECK(kept.tf.terms.at("keep") == 2);
    }

    std::cout << "ok\n";
    return 0;
}
