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
#include <utility>
#include <vector>

#include <finch/index/lexicon.hpp>
#include <finch/query/recommendation.hpp>
#include <finch/text/term_frequency.hpp>

using finch::query::RecommendedTerms;
using finch::query::RecommendationLimits;
using finch::query::recommend_terms;
using finch::text::FrequencyTable;
using finch::text::RecommendationFrequencies;
using finch::index::RecommendationDictionary;
using finch::index::CharacterIndex;

namespace {
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();

// 用一个词频表构造推荐词典，预算全部取uint64最大值
RecommendationDictionary dictionary(const FrequencyTable &table = {}) {
    RecommendationFrequencies frequencies;
    frequencies.documents = 1;
    frequencies.terms = table;
    for (const auto &entry : table) {
        frequencies.total_tokens += entry.second;
    }
    return RecommendationDictionary::build(frequencies,
        {{maximum, maximum, maximum, maximum, maximum}, maximum, maximum, maximum, maximum})
        .value();
}

// 生成一组足够大的查询预算
RecommendationLimits limits() {
    return {10000, 10000, maximum, 10000, 1000, 10000, 1000000, 10000};
}

// 断言失败且context等于给定值
bool rejected(std::string_view key,
    const RecommendationDictionary &dict,
    std::uint64_t k,
    const RecommendationLimits &l,
    std::string_view context) {
    auto r = recommend_terms(key, dict, k, l);
    return !r && r.error().context == context;
}

// 断言结果的词、距离顺序与字段一致
bool expect(const RecommendedTerms &r,
    const std::vector<std::string> &terms,
    const std::vector<std::uint64_t> &distances,
    const RecommendationDictionary &dict) {
    if (r.size() != terms.size()) {
        return false;
    }
    for (std::size_t i = 0; i < r.size(); ++i) {
        if (r[i].term != terms[i] || r[i].distance != distances[i]) {
            return false;
        }
        const auto id = dict.lexicon().find(terms[i]);
        if (!id || r[i].term_id != *id || r[i].frequency != *dict.frequency(r[i].term_id)) {
            return false;
        }
    }
    return true;
}
} // namespace

int main() {
    // 1. 与Siftwing黄金例子：距离优先于次数，同距离同次数按字节序
    {
        const auto d = dictionary({{"cat", 2}, {"bat", 5}, {"rat", 5}, {"act", 9}, {"dog", 100}});
        const auto l = limits();
        auto result = recommend_terms("cat", d, maximum, l);
        CHECK(result);
        CHECK(expect(result.value(), {"cat", "bat", "rat", "act"}, {0, 1, 1, 2}, d));

        for (std::uint64_t k : {1ULL, 2ULL, 3ULL, 4ULL, 5ULL}) {
            auto r = recommend_terms("cat", d, k, l);
            CHECK(r && r.value().size() == std::min<std::uint64_t>(k, 4));
            CHECK(r && r.value().front().term == "cat");
        }

        // 无共享字符：候选为空；空词典：成功返回空
        CHECK(recommend_terms("XYZ", d, 1, l).value().empty());
        CHECK(recommend_terms("cat", dictionary(), 1, l).value().empty());
    }

    // 2. 中文与Unicode标量距离
    {
        const auto l = limits();
        const auto cn = dictionary(
            {{"中国", 2}, {"中国人", 4}, {"中共", 3}, {"国中", 10}, {"a中", 3}, {"😀中", 3}});
        auto result = recommend_terms("中国", cn, maximum, l);
        CHECK(result);
        CHECK(expect(result.value(),
            {"中国", "中国人", "中共", "国中", "a中", "😀中"},
            {0, 1, 1, 2, 2, 2},
            cn));

        const auto repeated = dictionary({{"aa", 2}, {"ab", 4}, {"a", 3}});
        auto rep = recommend_terms("aa", repeated, maximum, l);
        CHECK(rep && expect(rep.value(), {"aa", "ab", "a"}, {0, 1, 1}, repeated));

        const auto insert = dictionary({{"ab", 1}});
        auto ins = recommend_terms("a", insert, 1, l);
        CHECK(ins && expect(ins.value(), {"ab"}, {1}, insert));
        auto del = recommend_terms("abc", insert, 1, l);
        CHECK(del && expect(del.value(), {"ab"}, {1}, insert));
    }

    // 3. 大小写精确匹配、组合字符不做NFC、零宽字符按原标量参与
    {
        const auto l = limits();
        const auto unicode =
            dictionary({{"😀a", 1}, {"中a", 2}, {"ea", 3}, {"e\u0301a", 4}, {"éa", 5}, {"Aa", 6}});
        auto result = recommend_terms("😀a", unicode, maximum, l);
        CHECK(result);
        CHECK(expect(result.value(),
            {"😀a", "Aa", "éa", "ea", "中a", "e\u0301a"},
            {0, 1, 1, 1, 1, 2},
            unicode));

        const auto exact_case = dictionary({{"A", 1}, {"a", 2}});
        auto exact = recommend_terms("A", exact_case, 1, l);
        CHECK(exact && expect(exact.value(), {"A"}, {0}, exact_case));
    }

    // 4. 候选只来自共享字符，不保证全局最近
    {
        const auto l = limits();
        const auto close = dictionary({{"q", 100}, {"zzzzz", 1}});
        auto close_result = recommend_terms("zzq", close, 1, l);
        CHECK(close_result && expect(close_result.value(), {"q"}, {2}, close));

        const auto restricted = dictionary({{"aqqqqqq", 1}, {"bb", 100}});
        auto restricted_result = recommend_terms("aa", restricted, 1, l);
        CHECK(restricted_result && expect(restricted_result.value(), {"aqqqqqq"}, {6}, restricted));
    }

    // 5. 八项预算与top_k边界
    {
        const auto d = dictionary({{"cat", 2}, {"bat", 5}, {"rat", 5}, {"act", 9}, {"dog", 100}});
        using L = RecommendationLimits;

        auto l = limits();
        l.max_query_bytes = 0;
        CHECK(rejected("", d, 0, l, "recommend.limits"));
        l = limits();
        l.max_query_scalars = 0;
        CHECK(rejected("", d, 0, l, "recommend.limits"));
        l = limits();
        l.max_top_k = 0;
        CHECK(rejected("", d, 0, l, "recommend.limits"));
        l = limits();
        l.max_character_links = 0;
        CHECK(rejected("", d, 0, l, "recommend.limits"));
        l = limits();
        l.max_candidates = 0;
        CHECK(rejected("", d, 0, l, "recommend.limits"));
        l = limits();
        l.max_candidate_bytes = 0;
        CHECK(rejected("", d, 0, l, "recommend.limits"));
        l = limits();
        l.max_distance_cells = 0;
        CHECK(rejected("", d, 0, l, "recommend.limits"));
        l = limits();
        l.max_output_bytes = 0;
        CHECK(rejected("", d, 0, l, "recommend.limits"));

        CHECK(rejected("", d, 0, limits(), "recommend.top_k"));
        l = limits();
        l.max_top_k = 1;
        CHECK(rejected("", d, 2, l, "recommend.top_k"));

        l = limits();
        l.max_query_bytes = 2;
        CHECK(rejected("cat", d, 1, l, "recommend.query_bytes"));
        l = limits();
        l.max_query_scalars = 2;
        CHECK(rejected("cat", d, 1, l, "recommend.query_scalars"));
        l = limits();
        l.max_character_links = 9;
        CHECK(rejected("cat", d, 1, l, "recommend.character_links"));
        l = limits();
        l.max_candidates = 3;
        CHECK(rejected("cat", d, 1, l, "recommend.candidates"));
        l = limits();
        l.max_candidate_bytes = 11;
        CHECK(rejected("cat", d, 1, l, "recommend.candidate_bytes"));
        l = limits();
        l.max_distance_cells = 35;
        CHECK(rejected("cat", d, 1, l, "recommend.work"));
        l = limits();
        l.max_output_bytes = 2;
        CHECK(rejected("cat", d, 1, l, "recommend.output_bytes"));
    }

    // 6. 预算端点：等于上限合法；输出字节只计选中的前缀
    {
        const auto d = dictionary({{"cat", 2}, {"bat", 5}, {"rat", 5}, {"act", 9}, {"dog", 100}});
        RecommendationLimits l{3, 3, 3, 10, 4, 12, 36, 9};
        auto r = recommend_terms("cat", d, 3, l);
        CHECK(r && r.value().size() == 3);
        l.max_output_bytes = 3;
        auto one = recommend_terms("cat", d, 1, l);
        CHECK(one && one.value().size() == 1);

        const auto cn = dictionary({{"中国", 1}, {"国中", 2}});
        RecommendationLimits cn_limits{6, 2, 2, 4, 2, 12, 8, 6};
        auto cn_result = recommend_terms("中国", cn, 1, cn_limits);
        CHECK(cn_result && cn_result.value().front().term == "中国");
        cn_limits.max_distance_cells = 7;
        CHECK(rejected("中国", cn, 1, cn_limits, "recommend.work"));

        // 未知字符不消耗候选与工作预算
        RecommendationLimits unknown{10000, 10000, maximum, 10000, 1, 1, 1, 10000};
        CHECK(recommend_terms("XYZ", d, maximum, unknown).value().empty());
        unknown.max_query_scalars = 1;
        CHECK(rejected("XYZ", dictionary(), 1, unknown, "recommend.query_scalars"));

        // 重复查询字符的字符列表只计一次
        RecommendationLimits repeated{6, 6, 3, 10, 4, 12, 72, 12};
        auto rep = recommend_terms("catcat", d, 3, repeated);
        CHECK(rep && rep.value().size() == 3);
    }

    // 7. 查询词形校验：空白、非法UTF-8、NUL的顺序
    {
        const auto d = dictionary({{"a", 2}, {"ab", 1}});
        const auto l = limits();
        CHECK(rejected("", d, 1, l, "recommend.query"));
        CHECK(rejected("a b", d, 1, l, "recommend.query"));
        CHECK(rejected("\t", d, 1, l, "recommend.query"));
        CHECK(rejected("a\xe3\x80\x80", d, 1, l, "recommend.query"));

        const std::vector<std::string> spaces{"\t",
            "\n",
            "\v",
            "\f",
            "\r",
            " ",
            "\xc2\x85",
            "\xc2\xa0",
            "\xe1\x9a\x80",
            "\xe2\x80\x80",
            "\xe2\x80\x89",
            "\xe2\x80\xa8",
            "\xe2\x80\xa9",
            "\xe2\x80\xaf",
            "\xe2\x81\x9f",
            "\xe3\x80\x80"};
        for (const auto &s : spaces) {
            CHECK(rejected("a" + s, d, 1, l, "recommend.query"));
        }

        for (const auto &bad : {std::string{"\xff"},
                 std::string{"\xc0\x80"},
                 std::string{"\xed\xa0\x80"},
                 std::string{"\xf4\x90\x80\x80"},
                 std::string{"a\xe4\xb8"}}) {
            CHECK(rejected(bad, d, 1, l, "recommend.utf8"));
        }
        CHECK(rejected(std::string{"a\0", 2}, d, 1, l, "recommend.nul"));
        CHECK(rejected(std::string{"\0\xff", 2}, d, 1, l, "recommend.utf8"));
        CHECK(rejected(std::string{"\0 ", 2}, d, 1, l, "recommend.nul"));

        // BOM 和 ZWJ 是普通标量，可作为合法词键查询
        const auto format = dictionary({{"\xef\xbb\xbf", 1}, {"a\xe2\x80\x8d", 2}});
        auto bom = recommend_terms("\xef\xbb\xbf", format, 1, l);
        CHECK(bom && bom.value().front().distance == 0);
        auto zwj = recommend_terms("a\xe2\x80\x8d", format, 1, l);
        CHECK(zwj && zwj.value().front().distance == 0);
    }

    // 8. 拥有存储：结果不借用输入、词典
    {
        std::string key = "a";
        auto d = dictionary({{"a", 2}});
        const auto l = limits();
        auto owned = recommend_terms(key, d, maximum, l);
        CHECK(owned && owned.value().size() == 1);
        key = "other";
        auto moved = std::move(d);
        CHECK(recommend_terms("a", d, 1, l).value().empty());
        owned.value().front().term = "changed";
        CHECK(moved.lexicon().terms().front() == "a");
    }

    std::cout << "ok\n";
    return 0;
}
