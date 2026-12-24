/*
 * PROJECT : FINCH
 * FILE    : candidates.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 候选文档召回
 */

#ifndef CANDIDATES_HPP
#define CANDIDATES_HPP

#include <cstdint>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/result.hpp>
#include <finch/index/inverted_index.hpp>
#include <finch/query/query.hpp>

namespace finch::query {

/**
 * 候选文档 ID 序列，按 DocumentId 严格递增且唯一。
 */
using CandidateDocuments = std::vector<finch::base::DocumentId>;

/**
 * 候选召回的三项预算，均须为正数，等于上限合法。
 */
struct CandidateLimits final {
    std::uint64_t max_query_terms = 0; // 查询唯一词键数上限，未知词也计入
    std::uint64_t max_postings = 0;    // 所有已知查询词的 Posting 列表长度总和上限
    std::uint64_t max_candidates = 0;  // 最终唯一命中文档数上限
};

/**
 * 将查询词映射到倒排索引，按 AND 取交集或按 OR 取并集，返回候选文档 ID。
 */
[[nodiscard]] base::Result<CandidateDocuments> collect_candidates(
    const Query &query, const finch::index::InvertedIndex &index, const CandidateLimits &limits);

} // namespace finch::query

#endif // CANDIDATES_HPP
