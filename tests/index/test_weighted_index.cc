/*
 * PROJECT : FINCH
 * FILE    : test_weighted_index.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <algorithm>
#include <array>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <finch/index/weighted_index.hpp>

using finch::base::DocumentId;
using finch::base::Result;
using finch::base::TermId;
using finch::index::IndexDocument;
using finch::index::InvertedIndex;
using finch::index::InvertedIndexLimits;
using finch::index::LexiconLimits;
using finch::index::smoothed_idf;
using finch::index::WeightedIndex;
using finch::index::WeightLimits;
using finch::index::WeightSerializationLimits;

namespace {
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();

WeightLimits generous() {
    return {maximum, maximum, maximum};
}

InvertedIndexLimits index_limits() {
    return {{maximum, maximum, maximum, maximum, maximum}, maximum, maximum, maximum, maximum};
}

// 由文档列表构建原始倒排索引
InvertedIndex raw(const std::vector<IndexDocument> &documents) {
    return InvertedIndex::build(documents, index_limits()).value();
}

// 相对误差比较
bool close(double a, double b) {
    return std::abs(a - b) <= 1e-12 * std::max(std::abs(a), std::abs(b));
}

// 断言 smoothed_idf 失败且 context 等于给定值
bool idf_fails(std::uint64_t n, std::uint64_t df, std::string_view context) {
    auto result = smoothed_idf(n, df);
    return !result && result.error().context == context;
}

// 断言 build 失败且 context 等于给定值
template <typename T>
bool fails(const Result<T> &result, std::string_view context) {
    return !result && result.error().context == context;
}
} // namespace

int main() {
    // 1. 手算例子：三篇文档，含一篇空文档
    //    空文档 UINT64_MAX；文档 7 只有 a:1；文档 0 有 a:4、b:3
    {
        const std::vector<IndexDocument> input{{DocumentId{maximum}, {{}, 0}},
            {DocumentId{7}, {{{"a", 1}}, 1}},
            {DocumentId{0}, {{{"a", 4}, {"b", 3}}, 7}}};
        auto source = raw(input);
        auto built = WeightedIndex::build(std::move(source), generous());
        CHECK(built);
        const auto &weighted = built.value();

        // 原始索引被接管
        CHECK(weighted.raw_index().statistics().documents == 3);
        CHECK(weighted.raw_index().statistics().total_postings == 3);

        // IDF：N=3，a 的 DF=2 → 1+ln(4/3)；b 的 DF=1 → 1+ln(4/2)
        const double idf_a = 1.0 + std::log(4.0 / 3.0);
        const double idf_b = 1.0 + std::log(4.0 / 2.0);
        CHECK(weighted.inverse_document_frequency(TermId{0})
              && close(*weighted.inverse_document_frequency(TermId{0}), idf_a));
        CHECK(weighted.inverse_document_frequency(TermId{1})
              && close(*weighted.inverse_document_frequency(TermId{1}), idf_b));
        CHECK(!weighted.inverse_document_frequency(TermId{2}));

        // 文档 0 的范数 sqrt((4*idf_a)^2 + (3*idf_b)^2)
        const double norm0 = std::sqrt(16 * idf_a * idf_a + 9 * idf_b * idf_b);
        CHECK(weighted.document_norm(DocumentId{0})
              && close(*weighted.document_norm(DocumentId{0}), norm0));
        CHECK(weighted.document_norm(DocumentId{7})
              && close(*weighted.document_norm(DocumentId{7}), idf_a));
        CHECK(weighted.document_norm(DocumentId{maximum}) == 0.0);
        CHECK(!weighted.document_norm(DocumentId{42}));

        // 归一化权重
        CHECK(weighted.weights(TermId{0})
              && close((*weighted.weights(TermId{0}))[0], 4 * idf_a / norm0));
        CHECK(weighted.weights(TermId{1})
              && close((*weighted.weights(TermId{1}))[0], 3 * idf_b / norm0));
        CHECK(weighted.weights(TermId{0}) && (*weighted.weights(TermId{0}))[1] == 1.0);
        CHECK(!weighted.weights(TermId{2}));

        // 原始 TF 未被修改
        CHECK(weighted.raw_index().postings(TermId{0})->front().term_frequency() == 4);
        CHECK(weighted.raw_index().postings(TermId{0})->at(1).term_frequency() == 1);
    }

    // 2. 3-4-5 单文档：IDF 都是 1，范数 5，权重 0.6 / 0.8
    {
        auto built =
            WeightedIndex::build(raw({{DocumentId{42}, {{{"a", 3}, {"b", 4}}, 7}}}), generous());
        CHECK(built);
        CHECK(*built.value().inverse_document_frequency(TermId{0}) == 1.0);
        CHECK(*built.value().document_norm(DocumentId{42}) == 5.0);
        CHECK(close(built.value().weights(TermId{0})->front(), 0.6));
        CHECK(close(built.value().weights(TermId{1})->front(), 0.8));
    }

    // 3. IDF 公式边界：1 <= DF <= N
    CHECK(smoothed_idf(maximum, maximum).value() == 1.0);
    CHECK(smoothed_idf(maximum, 1).value() >= 1.0);
    CHECK(idf_fails(0, 0, "weights.statistics"));
    CHECK(idf_fails(0, 1, "weights.statistics"));
    CHECK(idf_fails(1, 0, "weights.statistics"));
    CHECK(idf_fails(1, 2, "weights.statistics"));

    // 4. 空批次与全空文档
    {
        auto no = WeightedIndex::build(raw({}), generous());
        CHECK(no);
        CHECK(no.value().raw_index().statistics().documents == 0);
        CHECK(no.value().serialize({maximum}).value() == "SIFTWING-WEIGHTS 1 1\nS 0 0 0\n");

        auto all_empty = WeightedIndex::build(
            raw({{DocumentId{0}, {{}, 0}}, {DocumentId{42}, {{}, 0}}}), generous());
        CHECK(all_empty);
        CHECK(all_empty.value().raw_index().statistics().documents == 2);
        CHECK(*all_empty.value().document_norm(DocumentId{42}) == 0.0);
        CHECK(!all_empty.value().weights(TermId{0}));
    }

    // 5. 预算检查
    {
        const std::vector<IndexDocument> input{{DocumentId{maximum}, {{}, 0}},
            {DocumentId{7}, {{{"a", 1}}, 1}},
            {DocumentId{0}, {{{"a", 4}, {"b", 3}}, 7}}};
        const WeightLimits exact{3, 2, 3};
        auto ok = WeightedIndex::build(raw(input), exact);
        CHECK(ok);

        auto l = exact;
        --l.max_documents;
        CHECK(fails(WeightedIndex::build(raw(input), l), "weights.documents"));
        l = exact;
        --l.max_terms;
        CHECK(fails(WeightedIndex::build(raw(input), l), "weights.terms"));
        l = exact;
        --l.max_postings;
        CHECK(fails(WeightedIndex::build(raw(input), l), "weights.postings"));

        CHECK(fails(WeightedIndex::build(raw({}), {0, 1, 1}), "weights.limits"));
        CHECK(fails(WeightedIndex::build(raw({}), {1, 0, 1}), "weights.limits"));
        CHECK(fails(WeightedIndex::build(raw({}), {1, 1, 0}), "weights.limits"));
    }

    // 6. 序列化：确定性、字节预算、空批次
    {
        auto built =
            WeightedIndex::build(raw({{DocumentId{0}, {{{"a", 4}, {"b", 3}}, 7}}}), generous());
        CHECK(built);
        const auto bytes = built.value().serialize({maximum});
        CHECK(bytes);
        CHECK(bytes.value().find("SIFTWING-WEIGHTS 1 1\n") == 0);
        CHECK(bytes.value().find("\nS 1 7 2\n") != std::string::npos);
        CHECK(bytes.value().find("\nD 0 7 2 ") != std::string::npos);
        CHECK(bytes.value().find("\nT 0 ") != std::string::npos);
        CHECK(bytes.value().find("\nP 0 0 4 ") != std::string::npos);

        // 精确字节上限合法；少一失败；为零报 limits
        auto exact = built.value().serialize({bytes.value().size()});
        CHECK(exact && exact.value() == bytes.value());
        CHECK(fails(built.value().serialize({0}), "weights.serialization_limits"));
        CHECK(fails(
            built.value().serialize({bytes.value().size() - 1}), "weights.serialization_bytes"));

        // 结果拥有存储，对象销毁后仍有效
        std::string owned;
        {
            auto temporary =
                WeightedIndex::build(raw({{DocumentId{0}, {{{"a", 1}}, 1}}}), generous()).value();
            owned = temporary.serialize({maximum}).value();
        }
        CHECK(owned.find("SIFTWING-WEIGHTS 1 1\n") == 0);
    }

    std::cout << "ok\n";
    return 0;
}
