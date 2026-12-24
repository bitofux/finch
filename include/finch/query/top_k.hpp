/*
 * PROJECT : FINCH
 * FILE    : top_k.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 稳定top-k
 */

#ifndef TOP_K_HPP
#define TOP_K_HPP

#include <cstdint>

#include <finch/base/result.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/query/query.hpp>
#include <finch/query/ranking.hpp>

namespace finch::query {

/**
 * top-k 的预算：完整排序预算和请求条数上限，均须为正数，等于上限合法。
 */
struct TopKLimits final {
    RankingLimits ranking;       // 完整候选和评分预算
    std::uint64_t max_top_k = 0; // 请求条数上限
};

/**
 * 返回完整余弦排序结果的前 min(Query::top_k(), 候选数) 条。
 */
[[nodiscard]] base::Result<RankedDocuments> rank_top_k(
    const Query &query, const finch::index::WeightedIndex &index, const TopKLimits &limits);

} // namespace finch::query

#endif // TOP_K_HPP
