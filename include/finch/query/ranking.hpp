/*
 * PROJECT : FINCH
 * FILE    : ranking.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : TF-IDF余弦排序
 */

#ifndef RANKING_HPP
#define RANKING_HPP

#include <cstdint>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/result.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/query/candidates.hpp>
#include <finch/query/query.hpp>

namespace finch::query {

/**
 * 一篇命中文档及其相关性分数。
 */
struct RankedDocument final {
    finch::base::DocumentId document_id; // 命中文档的ID
    double score;                        // 单位向量内积，0 < score <= 1
};

/**
 * 完整排序结果，按分数降序、精确同分按DocumentId升序。
 */
using RankedDocuments = std::vector<RankedDocument>;

/**
 * 排序的四项预算，均须为正数，等于上限合法。
 */
struct RankingLimits final {
    CandidateLimits candidates;        // 候选召回三项预算
    std::uint64_t max_score_pairs = 0; // 候选数 C 乘已知唯一查询词数 T 的上限
};

/**
 * 内部先召回完整候选，再按TF-IDF余弦分数完整排序（不使用top_k截断）。
 */
[[nodiscard]] base::Result<RankedDocuments> rank_candidates(
    const Query &query, const finch::index::WeightedIndex &index, const RankingLimits &limits);

} // namespace finch::query

#endif // RANKING_HPP
