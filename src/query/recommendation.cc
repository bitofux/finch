/*
 * PROJECT : FINCH
 * FILE    : recommendation.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 推荐词查询 
 */

#include <finch/query/recommendation.hpp>

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <utf8.h>

#include <finch/base/unicode.hpp>

namespace finch::query {
namespace {

using Points = std::vector<std::uint32_t>;

base::Result<RecommendedTerms> fail(std::string context, std::string message) {
    return base::Result<RecommendedTerms>::failure({std::move(message), std::move(context)});
}

// 把词键按Unicode标量拆分
Points decode(std::string_view word) {
    Points points;
    auto it = word.begin();
    while (it != word.end()) {
        points.push_back(utf8::next(it, word.end()));
    }
    return points;
}

// 两个标量序列的Levenshtein距离：插入、删除、替换各1，滚动一行DP计算
std::uint64_t edit_distance(const Points &first, const Points &second) {
    // 让较短序列作为列，减少内存
    const auto &columns = first.size() <= second.size() ? first : second;
    const auto &rows = first.size() <= second.size() ? second : first;

    std::vector<std::uint64_t> row(columns.size() + 1);
    for (std::size_t j = 0; j < row.size(); ++j) {
        row[j] = static_cast<std::uint64_t>(j);
    }

    for (std::size_t i = 0; i < rows.size(); ++i) {
        auto diagonal = row[0];
        row[0] = static_cast<std::uint64_t>(i) + 1;
        for (std::size_t j = 0; j < columns.size(); ++j) {
            const auto above = row[j + 1];
            row[j + 1] = std::min({above + 1,
                row[j] + 1,
                diagonal + (rows[i] == columns[j] ? std::uint64_t{0} : std::uint64_t{1})});
            diagonal = above;
        }
    }
    return row.back();
}

struct Scored final {
    base::TermId id;        // 候选词在推荐词典中的TermId
    std::uint64_t distance; // 与查询词的编辑距离
};

} // namespace

base::Result<RecommendedTerms> recommend_terms(std::string_view key,
    const finch::index::RecommendationDictionary &dictionary,
    std::uint64_t top_k,
    const RecommendationLimits &limits) {
    // 1. 八项预算必须为正
    if (!limits.max_query_bytes || !limits.max_query_scalars || !limits.max_top_k
        || !limits.max_character_links || !limits.max_candidates || !limits.max_candidate_bytes
        || !limits.max_distance_cells || !limits.max_output_bytes) {
        return fail("recommend.limits", "recommendation requires eight positive limits");
    }

    // 2. top_k与查询词字节数
    if (!top_k || top_k > limits.max_top_k) {
        return fail("recommend.top_k", "requested top_k is out of range");
    }
    if (static_cast<std::uint64_t>(key.size()) > limits.max_query_bytes) {
        return fail("recommend.query_bytes", "query key exceeds byte budget");
    }

    // 3. UTF-8、NUL与词形
    const auto invalid = utf8::find_invalid(key.begin(), key.end());
    if (invalid != key.end()) {
        return fail(
            "recommend.utf8", "invalid UTF-8 at byte " + std::to_string(invalid - key.begin()));
    }
    const auto nul = key.find('\0');
    if (nul != key.npos) {
        return fail("recommend.nul", "NUL at byte " + std::to_string(nul));
    }
    if (key.empty()) {
        return fail("recommend.query", "query key must be nonempty without whitespace");
    }

    // 4. 统计标量数并拒绝含任何Unicode空白
    std::uint64_t m = 0;
    auto cursor = key.begin();
    while (cursor != key.end()) {
        if (base::is_white_space(utf8::next(cursor, key.end()))) {
            return fail("recommend.query", "query key must be nonempty without whitespace");
        }
        ++m;
    }
    if (m > limits.max_query_scalars) {
        return fail("recommend.query_scalars", "query key exceeds scalar budget");
    }

    // 5. 取查询词唯一字符的已知列表，检查关系预算
    const auto points = decode(key);
    std::set<char32_t> unique;
    for (const auto cp : points) {
        unique.insert(static_cast<char32_t>(cp));
    }
    std::vector<const std::vector<base::TermId> *> lists;
    std::uint64_t links = 0;
    for (const auto cp : unique) {
        const auto it = dictionary.characters().find(cp);
        if (it == dictionary.characters().end()) {
            continue;
        }
        const auto count = static_cast<std::uint64_t>(it->second.size());
        if (count > limits.max_character_links - links) {
            return fail("recommend.character_links", "character relation lists exceed budget");
        }
        links += count;
        lists.push_back(&it->second);
    }

    // 6. 求候选 TermId 的并集，检查候选数预算
    std::set<base::TermId> candidates;
    for (const auto *list : lists) {
        for (const auto id : *list) {
            if (candidates.find(id) != candidates.end()) {
                continue;
            }
            if (candidates.size() >= limits.max_candidates) {
                return fail("recommend.candidates", "unique candidate count exceeds budget");
            }
            candidates.insert(id);
        }
    }

    // 7. 检查全部候选的词键字节与距离工作预算
    const auto &terms = dictionary.lexicon().terms();
    const auto &frequencies = dictionary.frequencies();
    std::uint64_t bytes = 0;
    for (const auto id : candidates) {
        const auto count =
            static_cast<std::uint64_t>(terms[static_cast<std::size_t>(id.value())].size());
        if (count > limits.max_candidate_bytes - bytes) {
            return fail("recommend.candidate_bytes", "candidate term bytes exceed budget");
        }
        bytes += count;
    }
    std::uint64_t work = 0;
    for (const auto id : candidates) {
        const auto decoded = decode(terms[static_cast<std::size_t>(id.value())]);
        const auto n = static_cast<std::uint64_t>(decoded.size());
        // m > 0，用除法先检查 m*n 不超过剩余预算
        if (n > (limits.max_distance_cells - work) / m) {
            return fail("recommend.work", "candidate distance work exceeds budget");
        }
        work += m * n;
    }

    // 8. 计算每个候选的编辑距离
    std::vector<Scored> scored;
    scored.reserve(candidates.size());
    for (const auto id : candidates) {
        const auto word = decode(terms[static_cast<std::size_t>(id.value())]);
        scored.push_back({id, edit_distance(points, word)});
    }

    // 9. 按距离升序、累计次数降序、TermId升序排序；TermId按词键字节序递增
    std::sort(scored.begin(), scored.end(), [&](const Scored &a, const Scored &b) {
        if (a.distance != b.distance) {
            return a.distance < b.distance;
        }
        const auto af = frequencies[static_cast<std::size_t>(a.id.value())];
        const auto bf = frequencies[static_cast<std::size_t>(b.id.value())];
        if (af != bf) {
            return af > bf;
        }
        return a.id < b.id;
    });

    // 10. 检查返回前缀的输出字节预算
    const auto selected = top_k < scored.size() ? static_cast<std::size_t>(top_k) : scored.size();
    std::uint64_t output_bytes = 0;
    for (std::size_t i = 0; i < selected; ++i) {
        const auto length = static_cast<std::uint64_t>(
            terms[static_cast<std::size_t>(scored[i].id.value())].size());
        if (length > limits.max_output_bytes - output_bytes) {
            return fail("recommend.output_bytes", "output term bytes exceed budget");
        }
        output_bytes += length;
    }

    // 11. 生成拥有型结果
    RecommendedTerms result;
    result.reserve(selected);
    for (std::size_t i = 0; i < selected; ++i) {
        const auto &item = scored[i];
        const auto offset = static_cast<std::size_t>(item.id.value());
        result.push_back({item.id, terms[offset], item.distance, frequencies[offset]});
    }
    return base::Result<RecommendedTerms>::success(std::move(result));
}

} // namespace finch::query
