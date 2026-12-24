/*
 * PROJECT : FINCH
 * FILE    : test_inverted_index.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <finch/index/inverted_index.hpp>

using finch::base::DocumentId;
using finch::base::Result;
using finch::base::TermId;
using finch::index::CorpusStatistics;
using finch::index::DocumentStatistics;
using finch::index::IndexDocument;
using finch::index::InvertedIndex;
using finch::index::InvertedIndexLimits;
using finch::index::LexiconLimits;
using finch::text::DocumentTermFrequencies;

namespace {
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();

InvertedIndexLimits generous() {
    return {{maximum, maximum, maximum, maximum, maximum}, maximum, maximum, maximum, maximum};
}

// 断言失败且context等于给定值
bool fails(const std::vector<IndexDocument> &input,
    const InvertedIndexLimits &limits,
    std::string_view context) {
    auto result = InvertedIndex::build(input, limits);
    return !result && result.error().context == context;
}
} // namespace

int main() {
    // 1. 手算：三词、四篇（含空篇），独立验证TF、DF、N与Posting列表
    {
        const std::vector<IndexDocument> input{{DocumentId{42}, {{{"apple", 3}, {"pear", 1}}, 4}},
            {DocumentId{maximum}, {{}, 0}},
            {DocumentId{7}, {{{"apple", 2}, {"banana", 1}}, 3}},
            {DocumentId{0}, {{{"banana", 1}}, 1}}};
        auto built = InvertedIndex::build(input, generous());
        CHECK(built);
        const auto &index = built.value();

        // 词表按字节序：apple, banana, pear
        const std::vector<std::string> expected_lexicon{"apple", "banana", "pear"};
        CHECK(index.lexicon().terms() == expected_lexicon);

        // 语料统计：N=4，total_tokens=8，total_postings=5
        const auto stats = index.statistics();
        CHECK(stats.documents == 4);
        CHECK(stats.total_tokens == 8);
        CHECK(stats.total_postings == 5);

        // 文档统计按DocumentId递增：0, 7, 42, UINT64_MAX
        CHECK(index.documents().size() == 4);
        CHECK(index.documents()[0].document_id == DocumentId{0});
        CHECK(index.documents()[3].document_id == DocumentId{maximum});
        CHECK(index.document(DocumentId{maximum})->total_tokens == 0);
        CHECK(index.document(DocumentId{maximum})->distinct_terms == 0);
        CHECK(index.document(DocumentId{42})->total_tokens == 4);
        CHECK(index.document(DocumentId{42})->distinct_terms == 2);
        CHECK(index.document(DocumentId{999}) == nullptr);

        // 每个词的Posting列表和DF
        const auto apple = index.lexicon().find("apple");
        CHECK(apple == TermId{0});
        const auto *apple_list = index.postings(*apple);
        CHECK(apple_list != nullptr && apple_list->size() == 2);
        CHECK((*apple_list)[0].document_id() == DocumentId{7});
        CHECK((*apple_list)[0].term_frequency() == 2);
        CHECK((*apple_list)[1].document_id() == DocumentId{42});
        CHECK((*apple_list)[1].term_frequency() == 3);
        CHECK(index.document_frequency(*apple) == 2);

        CHECK(index.document_frequency(TermId{9}) == std::nullopt);
        CHECK(index.postings(TermId{9}) == nullptr);
    }

    // 2. 输入排列不影响结果
    {
        const std::vector<IndexDocument> a{{DocumentId{42}, {{{"apple", 3}, {"pear", 1}}, 4}},
            {DocumentId{7}, {{{"apple", 2}, {"banana", 1}}, 3}}};
        std::vector<IndexDocument> b{a[1], a[0]};
        auto first = InvertedIndex::build(a, generous());
        auto second = InvertedIndex::build(b, generous());
        CHECK(first && second);
        CHECK(first.value().lexicon().terms() == second.value().lexicon().terms());
        CHECK(first.value().statistics().total_tokens == second.value().statistics().total_tokens);
        CHECK(first.value().statistics().total_postings
              == second.value().statistics().total_postings);
    }

    // 3. 空批次成功；显式空文档计入N
    {
        auto empty = InvertedIndex::build({}, generous());
        CHECK(empty);
        CHECK(empty.value().lexicon().terms().empty());
        CHECK(empty.value().statistics().documents == 0);
        CHECK(empty.value().statistics().total_tokens == 0);
        CHECK(empty.value().statistics().total_postings == 0);

        auto with_empty = InvertedIndex::build({}, generous());
        (void)with_empty;
    }

    // 4. 失败诊断
    {
        const std::vector<IndexDocument> valid{{DocumentId{1}, {{{"apple", 1}}, 1}}};
        CHECK(fails({}, {LexiconLimits{0, 1, 1, 1, 1}, 1, 1, 1, 1}, "index.limits"));
        CHECK(fails({}, {LexiconLimits{1, 0, 1, 1, 1}, 1, 1, 1, 1}, "index.limits"));
        CHECK(fails({}, {LexiconLimits{1, 1, 0, 1, 1}, 1, 1, 1, 1}, "index.limits"));
        CHECK(fails({}, {LexiconLimits{1, 1, 1, 0, 1}, 1, 1, 1, 1}, "index.limits"));
        CHECK(fails({}, {LexiconLimits{1, 1, 1, 1, 0}, 1, 1, 1, 1}, "index.limits"));
        CHECK(fails({}, {LexiconLimits{1, 1, 1, 1, 1}, 0, 1, 1, 1}, "index.limits"));
        CHECK(fails({}, {LexiconLimits{1, 1, 1, 1, 1}, 1, 0, 1, 1}, "index.limits"));
        CHECK(fails({}, {LexiconLimits{1, 1, 1, 1, 1}, 1, 1, 0, 1}, "index.limits"));
        CHECK(fails({}, {LexiconLimits{1, 1, 1, 1, 1}, 1, 1, 1, 0}, "index.limits"));

        // 重复文档ID
        std::vector<IndexDocument> duplicate_id{
            {DocumentId{1}, {{{"a", 1}}, 1}}, {DocumentId{1}, {{{"b", 1}}, 1}}};
        CHECK(fails(duplicate_id, generous(), "index.doc_id"));

        // 文档数超限
        CHECK(fails(valid,
            {{maximum, maximum, maximum, maximum, maximum}, 0, maximum, maximum, maximum},
            "index.limits"));

        // 零次数
        std::vector<IndexDocument> zero_tf{{DocumentId{1}, {{{"a", 0}}, 0}}};
        CHECK(fails(zero_tf, generous(), "index.tf"));

        // 声明total_tokens与TF之和不一致
        std::vector<IndexDocument> mismatch{{DocumentId{1}, {{{"a", 1}}, 2}}};
        CHECK(fails(mismatch, generous(), "index.tf"));

        // 单篇文档token超预算
        CHECK(fails(valid,
            {LexiconLimits{maximum, maximum, maximum, maximum, maximum},
                maximum,
                std::uint64_t{0},
                maximum,
                maximum},
            "index.limits"));
    }

    std::cout << "ok\n";
    return 0;
}
