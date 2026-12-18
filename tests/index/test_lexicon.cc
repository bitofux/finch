/*
 * PROJECT : FINCH
 * FILE    : test_lexicon.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 测试词表与推荐词典 
 */

#include "support/check.hpp"

#include <cstdint>
#include <lexbor/html/tree.h>
#include <lexbor/html/tree/active_formatting.h>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <finch/index/lexicon.hpp>

using finch::base::Result;
using finch::base::TermId;
using finch::index::CharacterIndex;
using finch::index::Lexicon;
using finch::index::LexiconLimits;
using finch::index::RecommendationDictionary;
using finch::index::RecommendationDictionaryLimits;
using finch::text::RecommendationFrequencies;

namespace {
const LexiconLimits lex_limits{100, 1000, 100, 100, 1000};
const RecommendationDictionaryLimits rec_limits{lex_limits, 100, 1000, 100, 100};

// 断言失败且context等于给定值
template <typename T>
bool fails(const Result<T> &result, std::string_view context) {
    return !result && result.error().context == context;
}

// 由原始字节构造字符串
std::string bytes(std::initializer_list<unsigned> values) {
    std::string output;
    for (const auto value : values) {
        output += static_cast<char>(value);
    }
    return output;
}
} // namespace

int main() {
    // 1. 词表按UTF-8字节序排序去重，ID与词一一对应
    {
        std::vector<std::string_view> input{"😀a", "中中", "b", "a", "中中"};
        const std::vector<std::string> expected{"a", "b", "中中", "😀a"};
        auto built = Lexicon::build(input, lex_limits);
        CHECK(built);
        auto lex = std::move(built).value();
        CHECK(lex.terms() == expected);

        for (std::size_t i = 0; i < expected.size(); ++i) {
            const TermId id{static_cast<std::uint64_t>(i)};
            CHECK(lex.find(expected[i]) == id);
            CHECK(lex.term(id) == std::string_view{expected[i]});
        }

        // 精确查找：不做大小写折叠或校验
        CHECK(!lex.find("A"));
        CHECK(!lex.find(""));
        CHECK(!lex.find(bytes({0xff})));
        CHECK(!lex.term(TermId{4}));
        CHECK(!lex.term(TermId{std::numeric_limits<std::uint64_t>::max()}));

        // 输入顺序和重复不影响结果
        std::rotate(input.begin(), input.begin() + 1, input.end());
        auto permuted = Lexicon::build(input, lex_limits);
        CHECK(permuted);
        CHECK(permuted.value().terms() == expected);

        // 不同的词集合会改变局部ID
        auto changed = Lexicon::build({"0", "a", "b"}, lex_limits);
        CHECK(changed);
        CHECK(changed.value().find("a") == TermId{1});
        CHECK(lex.find("a") == TermId{0});

        // 空词表合法；不折叠大小写、不做NFC、不过滤标点和BOM
        auto empty_lex = Lexicon::build({}, lex_limits);
        CHECK(empty_lex && empty_lex.value().terms().empty());

        auto literal = Lexicon::build({"A", "a", "é", "e\u0301", "#", "\xef\xbb\xbf"}, lex_limits);
        CHECK(literal && literal.value().terms().size() == 6);
    }

    // 2. 词表输入校验
    {
        CHECK(fails(Lexicon::build({bytes({0x80})}, lex_limits), "lexicon.utf8"));
        CHECK(fails(Lexicon::build({bytes({0xed, 0xa0, 0x80})}, lex_limits), "lexicon.utf8"));
        CHECK(fails(Lexicon::build({std::string{"a\0b", 3}}, lex_limits), "lexicon.nul"));
        CHECK(fails(Lexicon::build({"", bytes({0xff})}, lex_limits), "lexicon.utf8"));
        CHECK(fails(Lexicon::build({""}, lex_limits), "lexicon.term"));
        CHECK(fails(Lexicon::build({"a b"}, lex_limits), "lexicon.term"));
        CHECK(fails(Lexicon::build({"a\xe3\x80\x80"
                                    "b"},
                        lex_limits),
            "lexicon.term"));
    }

    // 3. 词表预算：等于上限合法，少一失败；为零报limits
    {
        std::vector<std::string_view> input{"😀a", "中中", "b", "a", "中中"};
        const LexiconLimits exact{5, 19, 6, 4, 13};
        CHECK(Lexicon::build(input, exact));

        auto l = exact;
        --l.max_input_terms;
        CHECK(fails(Lexicon::build(input, l), "lexicon.input_terms"));
        l = exact;
        --l.max_input_bytes;
        CHECK(fails(Lexicon::build(input, l), "lexicon.input_bytes"));
        l = exact;
        --l.max_term_bytes;
        CHECK(fails(Lexicon::build(input, l), "lexicon.term_bytes"));
        l = exact;
        --l.max_distinct_terms;
        CHECK(fails(Lexicon::build(input, l), "lexicon.distinct_terms"));
        l = exact;
        --l.max_vocabulary_bytes;
        CHECK(fails(Lexicon::build(input, l), "lexicon.vocabulary_bytes"));

        CHECK(fails(Lexicon::build({}, {0, 1, 1, 1, 1}), "lexicon.limits"));
        CHECK(fails(Lexicon::build({}, {1, 0, 1, 1, 1}), "lexicon.limits"));
        CHECK(fails(Lexicon::build({}, {1, 1, 0, 1, 1}), "lexicon.limits"));
        CHECK(fails(Lexicon::build({}, {1, 1, 1, 0, 1}), "lexicon.limits"));
        CHECK(fails(Lexicon::build({}, {1, 1, 1, 1, 0}), "lexicon.limits"));
    }

    // 4. 移动语义：源词表清空，自移动保持
    {
        auto owned = Lexicon::build({"独立"}, lex_limits).value();
        CHECK(owned.find("独立") == TermId{0});
        auto moved = std::move(owned);
        CHECK(owned.terms().empty());
        CHECK(!owned.find("独立"));
        CHECK(moved.find("独立") == TermId{0});

        auto *same = &moved;
        moved = std::move(*same);
        CHECK(moved.find("独立") == TermId{0});
    }

    // 5. 推荐词典：词表、频次、字符索引与元数据对齐
    {
        const RecommendationFrequencies frequencies{
            {{"a", 2}, {"b", 1}, {"中中", 3}, {"😀a", 4}}, 10, 2};
        auto built = RecommendationDictionary::build(frequencies, rec_limits);
        CHECK(built);
        auto dictionary = std::move(built).value();

        const std::vector<std::string> expected{"a", "b", "中中", "😀a"};
        CHECK(dictionary.lexicon().terms() == expected);
        const std::vector<std::uint64_t> expected_frequencies{2, 1, 3, 4};
        CHECK(dictionary.frequencies() == expected_frequencies);
        CHECK(dictionary.documents() == 2);
        CHECK(dictionary.total_tokens() == 10);

        const CharacterIndex characters{{U'a', {TermId{0}, TermId{3}}},
            {U'b', {TermId{1}}},
            {U'中', {TermId{2}}},
            {U'😀', {TermId{3}}}};
        CHECK(dictionary.characters() == characters);

        CHECK(dictionary.frequency(TermId{0}) == 2);
        CHECK(!dictionary.frequency(TermId{4}));
        CHECK(!dictionary.frequency(TermId{std::numeric_limits<std::uint64_t>::max()}));
    }

    // 6. 推荐词典预算：九项等于上限合法，少一失败；为零报limits
    {
        const RecommendationFrequencies frequencies{
            {{"a", 2}, {"b", 1}, {"中中", 3}, {"😀a", 4}}, 10, 2};
        const RecommendationDictionaryLimits exact{{4, 13, 6, 4, 13}, 2, 10, 4, 5};
        CHECK(RecommendationDictionary::build(frequencies, exact));

        auto l = exact;
        --l.lexicon.max_input_terms;
        CHECK(fails(RecommendationDictionary::build(frequencies, l), "lexicon.input_terms"));
        l = exact;
        --l.lexicon.max_input_bytes;
        CHECK(fails(RecommendationDictionary::build(frequencies, l), "lexicon.input_bytes"));
        l = exact;
        --l.lexicon.max_term_bytes;
        CHECK(fails(RecommendationDictionary::build(frequencies, l), "lexicon.term_bytes"));
        l = exact;
        --l.lexicon.max_distinct_terms;
        CHECK(fails(RecommendationDictionary::build(frequencies, l), "lexicon.distinct_terms"));
        l = exact;
        --l.lexicon.max_vocabulary_bytes;
        CHECK(fails(RecommendationDictionary::build(frequencies, l), "lexicon.vocabulary_bytes"));
        l = exact;
        --l.max_documents;
        CHECK(fails(RecommendationDictionary::build(frequencies, l), "dictionary.documents"));
        l = exact;
        --l.max_total_tokens;
        CHECK(fails(RecommendationDictionary::build(frequencies, l), "dictionary.total_tokens"));
        l = exact;
        --l.max_characters;
        CHECK(fails(RecommendationDictionary::build(frequencies, l), "dictionary.characters"));
        l = exact;
        --l.max_character_links;
        CHECK(fails(RecommendationDictionary::build(frequencies, l), "dictionary.character_links"));

        CHECK(fails(
            RecommendationDictionary::build({}, {lex_limits, 0, 1, 1, 1}), "dictionary.limits"));
        CHECK(fails(
            RecommendationDictionary::build({}, {lex_limits, 1, 0, 1, 1}), "dictionary.limits"));
        CHECK(fails(
            RecommendationDictionary::build({}, {lex_limits, 1, 1, 0, 1}), "dictionary.limits"));
        CHECK(fails(
            RecommendationDictionary::build({}, {lex_limits, 1, 1, 1, 0}), "dictionary.limits"));
    }

    // 7. 累计表自洽校验
    {
        auto frequencies = RecommendationFrequencies{{{"a", 2}, {"b", 1}}, 3, 1};
        auto bad = frequencies;
        bad.documents = 0;
        CHECK(fails(RecommendationDictionary::build(bad, rec_limits), "dictionary.table"));

        bad = frequencies;
        ++bad.total_tokens;
        CHECK(fails(RecommendationDictionary::build(bad, rec_limits), "dictionary.table"));

        bad = frequencies;
        bad.terms["a"] = 0;
        CHECK(fails(RecommendationDictionary::build(bad, rec_limits), "dictionary.table"));

        bad = frequencies;
        bad.terms["a b"] = 1;
        CHECK(fails(RecommendationDictionary::build(bad, rec_limits), "lexicon.term"));

        // 空交付表合法；交付空文档保留documents计数
        auto empty = RecommendationDictionary::build({}, rec_limits);
        CHECK(empty && empty.value().characters().empty());
        auto empty_docs = RecommendationDictionary::build({{}, 0, 2}, rec_limits);
        CHECK(empty_docs && empty_docs.value().documents() == 2);
        (void)frequencies;
    }

    // 8. 溢出检查
    {
        using U64 = std::uint64_t;
        const U64 maximum = std::numeric_limits<U64>::max();
        auto wide = rec_limits;
        wide.max_documents = maximum;
        wide.max_total_tokens = maximum;
        auto full = RecommendationDictionary::build({{{"a", maximum}}, maximum, maximum}, wide);
        CHECK(full && full.value().frequency(TermId{0}) == maximum);
        CHECK(fails(RecommendationDictionary::build({{{"a", maximum}, {"b", 1}}, maximum, 1}, wide),
            "dictionary.overflow"));
    }

    // 9. 推荐词典拥有存储；移动后源为空且合法
    {
        auto frequencies = RecommendationFrequencies{{{"a", 2}}, 2, 1};
        auto built = RecommendationDictionary::build(frequencies, rec_limits);
        CHECK(built);
        auto dictionary = std::move(built).value();
        frequencies.terms.clear();
        CHECK(dictionary.lexicon().terms() == std::vector<std::string>{"a"});

        auto moved = std::move(dictionary);
        CHECK(dictionary.lexicon().terms().empty());
        CHECK(dictionary.frequencies().empty());
        CHECK(dictionary.characters().empty());
        CHECK(dictionary.documents() == 0);
        CHECK(dictionary.total_tokens() == 0);
        CHECK(moved.frequency(TermId{0}) == 2);
    }

    std::cout << "ok\n";
    return 0;
}
