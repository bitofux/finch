/*
 * PROJECT : FINCH
 * FILE    : recommendation.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 推荐词查询
 */

#ifndef RECOMMENDATION_HPP
#define RECOMMENDATION_HPP

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <finch/base/result.hpp>
#include <finch/base/term_id.hpp>
#include <finch/index/lexicon.hpp>

namespace finch::query {

/**
 * 推荐查询的八项预算，均须为正数，等于上限合法。
 */
struct RecommendationLimits final {
    std::uint64_t max_query_bytes = 0;     // 完整查询词键的UTF-8字节数
    std::uint64_t max_query_scalars = 0;   // 完整查询词键的Unicode标量数
    std::uint64_t max_top_k = 0;           // 请求top_k的上限，k须在[1, max_top_k]
    std::uint64_t max_character_links = 0; // 唯一查询字符的字符索引列表长度之和
    std::uint64_t max_candidates = 0;      // 共享字符并集去重后的候选词数
    std::uint64_t max_candidate_bytes = 0; // 全部候选词键的UTF-8字节和
    std::uint64_t max_distance_cells = 0;  // 全部候选M*L的DP非边界单元总数
    std::uint64_t max_output_bytes = 0;    // 返回前缀中词文本的UTF-8字节和
};

/**
 * 一项推荐结果，拥有自己的词文本。
 */
struct RecommendedTerm final {
    base::TermId term_id;    // 原推荐词典中的局部词项编号
    std::string term;        // 独立拥有的词键，不借用词典
    std::uint64_t distance;  // 与查询词的Unicode标量Levenshtein距离
    std::uint64_t frequency; // 该词的推荐累计出现次数，不是DF或单文档TF
};

/**
 * 已按距离升序、累计次数降序、UTF-8字节序升序排序的推荐结果前缀。
 */
using RecommendedTerms = std::vector<RecommendedTerm>;

/**
 * 在共享字符候选集中计算编辑距离并返回前min(top_k, 候选数)项，不扫描整个词典。
 */
[[nodiscard]] base::Result<RecommendedTerms> recommend_terms(std::string_view key,
    const finch::index::RecommendationDictionary &dictionary,
    std::uint64_t top_k,
    const RecommendationLimits &limits);

} // namespace finch::query

#endif // RECOMMENDATION_HPP
