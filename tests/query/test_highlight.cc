/*
 * PROJECT : FINCH
 * FILE    : test_highlight.cc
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
#include <finch/query/highlight.hpp>
#include <finch/query/query.hpp>
#include <finch/text/stop_words.hpp>
#include <finch/text/text_pipeline.hpp>
#include <finch/text/tokenizer.hpp>

using finch::base::Result;
using finch::query::HighlightLimits;
using finch::query::HighlightSpan;
using finch::query::make_highlight;
using finch::query::Query;
using finch::query::QueryLimits;
using finch::query::QueryMode;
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
const HighlightLimits plenty{10000, 100, 10000, 1000000, 1000, 100000};

// 测试用分词器：按 '|' 切出词键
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

Query highlight_query(const TextPipeline &pipeline, std::string_view words) {
    auto result = Query::from_text(words, pipeline, {QueryMode::any, 1}, query_limits);
    CHECK(result);
    return std::move(result).value();
}

// 断言 HTML 和区间与手写预期一致
bool sample(const TextPipeline &pipeline,
    std::string_view words,
    std::string_view text,
    std::string_view html,
    const std::vector<HighlightSpan> &spans) {
    auto query = highlight_query(pipeline, words);
    auto result = make_highlight(query, text, plenty);
    if (!result) {
        return false;
    }
    const auto &h = result.value();
    if (h.html != html || h.spans.size() != spans.size()) {
        return false;
    }
    for (std::size_t i = 0; i < spans.size(); ++i) {
        if (h.spans[i].byte_offset != spans[i].byte_offset
            || h.spans[i].byte_length != spans[i].byte_length) {
            return false;
        }
    }
    return true;
}

bool fails(const Result<finch::query::Highlight> &result, std::string_view context) {
    return !result && result.error().context == context;
}
} // namespace

int main() {
    auto pipeline = make_pipeline();

    // 1. 基本高亮、大小写、重叠合并、中文、emoji、转义
    CHECK(sample(*pipeline,
        "red",
        "Red RED red",
        "<mark>Red</mark> <mark>RED</mark> <mark>red</mark>",
        {{0, 3}, {4, 3}, {8, 3}}));
    CHECK(sample(*pipeline, "aa|aaa", "zaaaa", "z<mark>aaaa</mark>", {{1, 4}}));
    CHECK(sample(*pipeline, "ab|bc", "zabc", "z<mark>abc</mark>", {{1, 3}}));
    CHECK(sample(*pipeline, "a|b", "abba", "<mark>abba</mark>", {{0, 4}}));
    CHECK(sample(*pipeline, "a|b", "a b", "<mark>a</mark> <mark>b</mark>", {{0, 1}, {2, 1}}));
    CHECK(sample(
        *pipeline, "中国|中国人", "<中国人>&", "&lt;<mark>中国人</mark>&gt;&amp;", {{1, 9}}));
    CHECK(sample(
        *pipeline, "😀", "中😀尾😀", "中<mark>😀</mark>尾<mark>😀</mark>", {{3, 4}, {10, 4}}));
    CHECK(sample(*pipeline, "he", "the", "t<mark>he</mark>", {{1, 2}}));
    CHECK(sample(*pipeline,
        "x",
        "<script>\"'&</script>",
        "&lt;script&gt;&quot;&#39;&amp;&lt;/script&gt;",
        {}));
    CHECK(sample(*pipeline,
        "script",
        "<script>RED</script>",
        "&lt;<mark>script</mark>&gt;RED&lt;/<mark>script</mark>&gt;",
        {{1, 6}, {13, 6}}));
    CHECK(sample(*pipeline, "<|&|\"|'", "<&\"'", "<mark>&lt;&amp;&quot;&#39;</mark>", {{0, 4}}));
    CHECK(sample(*pipeline, "amp", "&", "&amp;", {}));
    CHECK(sample(*pipeline, "x", "&lt;<mark>", "&amp;lt;&lt;mark&gt;", {}));
    CHECK(sample(*pipeline,
        "\xc3\xa9",
        "\xc3\x89\xc3\xa9 e\xcc\x81",
        "\xc3\x89<mark>\xc3\xa9</mark> e\xcc\x81",
        {{2, 2}}));
    CHECK(sample(*pipeline,
        "\xf0\x9f\x91\xa9",
        "\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7",
        "\xf0\x9f\x91\xa8\xe2\x80\x8d<mark>\xf0\x9f\x91\xa9</mark>\xe2\x80\x8d\xf0\x9f\x91\xa7",
        {{7, 4}}));
    CHECK(sample(*pipeline, "x", "", "", {}));
    CHECK(sample(*pipeline, "x", " \t\n", " \t\n", {}));
    CHECK(sample(*pipeline, "x", "\xef\xbb\xbfX", "\xef\xbb\xbf<mark>X</mark>", {{3, 1}}));

    // 2. 六项预算为 0
    {
        const auto q = highlight_query(*pipeline, "a|bc|a");
        for (int i = 0; i < 6; ++i) {
            auto limits = plenty;
            switch (i) {
                case 0:
                    limits.max_text_bytes = 0;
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
                case 4:
                    limits.max_spans = 0;
                    break;
                default:
                    limits.max_output_bytes = 0;
                    break;
            }
            CHECK(fails(make_highlight(q, "", limits), "highlight.limits"));
        }

        // 3. 文本、查询、工作预算边界
        auto limits = plenty;
        limits.max_text_bytes = 2;
        CHECK(fails(make_highlight(q, "中", limits), "highlight.text_bytes"));
        limits.max_text_bytes = 3;
        auto ok = make_highlight(q, "中", limits);
        CHECK(ok && ok.value().html == "中");

        limits = plenty;
        limits.max_query_terms = 1;
        CHECK(fails(make_highlight(q, "", limits), "highlight.query_terms"));
        limits.max_query_terms = 2;
        limits.max_query_bytes = 2;
        CHECK(fails(make_highlight(q, "", limits), "highlight.query_bytes"));
        limits.max_query_bytes = 3;
        limits.max_match_pairs = 6;
        auto exact = make_highlight(q, "ab", limits);
        CHECK(exact && exact.value().html == "<mark>a</mark>b");
        limits.max_match_pairs = 5;
        CHECK(fails(make_highlight(q, "ab", limits), "highlight.work"));
        CHECK(fails(make_highlight(q, "zz", limits), "highlight.work"));
        auto empty = make_highlight(q, "", limits);
        CHECK(empty && empty.value().html.empty());
    }

    // 4. 区间数量按合并后计；输出字节包含实体和标签
    {
        const auto one = highlight_query(*pipeline, "a");
        auto limits = plenty;
        limits.max_spans = 1;
        CHECK(fails(make_highlight(one, "a a", limits), "highlight.spans"));
        auto merged = make_highlight(one, "aaaa", limits);
        CHECK(merged && merged.value().spans[0].byte_length == 4);
        limits.max_spans = 2;
        auto two = make_highlight(one, "a a", limits);
        CHECK(two && two.value().spans.size() == 2);

        const std::vector<std::pair<std::string, std::uint64_t>> cases{
            {"a", 14}, {"&", 5}, {"'", 5}, {"\"", 6}, {"<", 4}, {">", 4}};
        for (const auto &item : cases) {
            limits = plenty;
            limits.max_output_bytes = item.second;
            auto ok = make_highlight(one, item.first, limits);
            CHECK(ok && ok.value().html.size() == item.second);
            --limits.max_output_bytes;
            CHECK(fails(make_highlight(one, item.first, limits), "highlight.output_bytes"));
        }

        const auto special = highlight_query(*pipeline, "&");
        limits = plenty;
        limits.max_output_bytes = 18;
        auto marked = make_highlight(special, "&", limits);
        CHECK(marked && marked.value().html == "<mark>&amp;</mark>");
        limits.max_output_bytes = 17;
        CHECK(fails(make_highlight(special, "&", limits), "highlight.output_bytes"));
    }

    // 5. 非法 UTF-8 和 NUL：早期命中、输出超限不能掩盖非法尾部
    {
        const auto one = highlight_query(*pipeline, "a");
        for (const auto &bad : std::vector<std::string>{std::string("\xc0\xaf", 2),
                 std::string("\xed\xa0\x80", 3),
                 std::string("\xf4\x90\x80\x80", 4),
                 std::string("\xf0\x9f\x98", 3),
                 std::string("\x80", 1),
                 std::string("\xff", 1),
                 std::string("\xe2"
                             "A",
                     2)}) {
            for (const auto &prefix : std::vector<std::string>{"a", "中国"}) {
                auto limits = plenty;
                limits.max_output_bytes = 1;
                auto result = make_highlight(one, prefix + bad, limits);
                CHECK(fails(result, "highlight.utf8"));
                CHECK(!result
                      && result.error().message.find(std::to_string(prefix.size()))
                             != std::string::npos);
            }
        }
        auto nul = make_highlight(one, std::string("a\0z", 3), plenty);
        CHECK(fails(nul, "highlight.nul"));
        CHECK(!nul && nul.error().message.find("1") != std::string::npos);
        CHECK(fails(make_highlight(one, std::string("\0\xff", 2), plenty), "highlight.utf8"));
        auto limits = plenty;
        limits.max_text_bytes = 1;
        CHECK(fails(make_highlight(one, std::string("a\xff", 2), limits), "highlight.text_bytes"));
        limits = plenty;
        limits.max_spans = 1;
        limits.max_output_bytes = 1;
        CHECK(fails(make_highlight(one, "a a", limits), "highlight.spans"));
        auto largest = make_highlight(one, "\xf4\x8f\xbf\xbf", plenty);
        CHECK(largest && largest.value().html.size() == 4);
    }

    // 6. 移动后的 Query 拒绝；结果拥有存储；模式不影响
    {
        auto moved = highlight_query(*pipeline, "a");
        auto owner = std::move(moved);
        CHECK(fails(make_highlight(moved, "", plenty), "highlight.query"));
        auto ok = make_highlight(owner, "A", plenty);
        CHECK(ok && ok.value().html == "<mark>A</mark>");

        auto owned = [] {
            auto p = make_pipeline();
            auto input = highlight_query(*p, "中国");
            std::string body = "<中国>";
            return make_highlight(input, body, plenty).value();
        }();
        auto copy = owned;
        copy.html.clear();
        copy.spans.clear();
        CHECK(owned.html == "&lt;<mark>中国</mark>&gt;" && owned.spans[0].byte_offset == 1
              && copy.spans.empty());

        const HighlightLimits wide{maximum, maximum, maximum, maximum, maximum, maximum};
        auto huge = make_highlight(highlight_query(*pipeline, "a"), "A", wide);
        CHECK(huge && huge.value().html == "<mark>A</mark>");
    }

    std::cout << "ok\n";
    return 0;
}
