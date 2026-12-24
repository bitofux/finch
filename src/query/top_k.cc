/*
 * PROJECT : FINCH
 * FILE    : top_k.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 稳定top-k 
 */

#include <finch/query/top_k.hpp>

#include <utility>

namespace finch::query {

base::Result<RankedDocuments> rank_top_k(
    const Query &query, const finch::index::WeightedIndex &index, const TopKLimits &limits) {
    using Output = base::Result<RankedDocuments>;

    // 1. 条数上限必须为正
    if (limits.max_top_k == 0) {
        return Output::failure({"top_k limit must be positive", "top_k.limits"});
    }

    // 2. 请求条数必须在 [1, max_top_k] 内
    const auto k = query.top_k();
    if (k == 0 || k > limits.max_top_k) {
        return Output::failure({"requested top_k exceeds result budget", "top_k.top_k"});
    }

    // 3. 先完整排序；排序和候选的错误原样返回
    auto ranked = rank_candidates(query, index, limits.ranking);
    if (!ranked) {
        return Output::failure(std::move(ranked).error());
    }

    // 4. 只保留前 min(k, 候选数) 条，不补齐、不按 k 预分配
    auto documents = std::move(ranked).value();
    if (k < documents.size()) {
        documents.erase(
            documents.begin() + static_cast<RankedDocuments::difference_type>(k), documents.end());
    }

    return Output::success(std::move(documents));
}

} // namespace finch::query
