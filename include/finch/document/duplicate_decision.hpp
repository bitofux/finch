/*
 * PROJECT : FINCH
 * FILE    : duplicate_decision.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : SimHash去重决策
 */

#ifndef DUPLICATE_DECISION_HPP
#define DUPLICATE_DECISION_HPP

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/result.hpp>
#include <finch/document/simhash.hpp>

namespace finch::document {

/**
 * 去重候选：文档身份、来源路径和可选指纹。
 */
struct DuplicateCandidate final {
    base::DocumentId doc_id;              // 文档身份；同一批必须唯一
    std::string source;                   // 相对来源路径；同一批必须唯一
    std::optional<SimHash64> fingerprint; // 无特征时为nullopt
};

/**
 * 本批去重策略；只与已保留者比较、取最早命中、非传递是固定规则。
 */
struct DuplicatePolicy final {
    std::uint32_t max_hamming_distance = 3; // 判重阈值，范围0到64，等于阈值也算重复
};

/**
 * 去重决策的四项预算，均须为正数，等于上限合法。
 */
struct DuplicateLimits final {
    std::uint64_t max_documents = 0;               // 候选总数上限，包括无特征候选
    std::uint64_t max_source_path_bytes = 0;       // 单个来源路径的字节数上限
    std::uint64_t max_total_source_path_bytes = 0; // 所有来源路径字节总和上限
    std::uint64_t max_comparisons = 0;             // 实际执行的指纹比较次数上限
};

/**
 * 单个候选的去重结果。
 */
enum class DuplicateDisposition {
    kept,       // 有指纹且未命中任何已保留文档，进入搜索保留集合
    duplicate,  // 命中某个已保留文档，不进入搜索保留集合
    no_features // 没有指纹，跳过搜索保留集合
};

/**
 * 重复命中依据，指向本批先前已保留的文档。
 */
struct DuplicateMatch final {
    base::DocumentId retained_id; // 最早命中的已保留文档
    std::uint32_t distance = 0;   // 实际汉明距离，0到64且不大于阈值
};

/**
 * 单个候选的完整决策。
 */
struct DuplicateDecision final {
    base::DocumentId doc_id;                                              // 本候选身份，不重新编号
    std::string source;                                                   // 来源路径副本
    DuplicateDisposition disposition = DuplicateDisposition::no_features; // 决策结果
    std::optional<DuplicateMatch> match;                                  // 仅duplicate有值
};

/**
 * 去重报告的统计计数。
 */
struct DuplicateCounts final {
    std::uint64_t input = 0;       // 候选总数
    std::uint64_t kept = 0;        // 保留的候选数
    std::uint64_t duplicates = 0;  // 判为重复的候选数
    std::uint64_t no_features = 0; // 无指纹的候选数
    std::uint64_t comparisons = 0; // 实际执行的指纹比较次数
};

/**
 * 去重报告：策略副本、按来源路径排序的决策和计数。
 */
struct DuplicateReport final {
    DuplicatePolicy policy;                   // 实际使用的策略
    std::vector<DuplicateDecision> decisions; // 按来源路径排序
    DuplicateCounts counts;                   // 统计计数
};

/**
 * 完整预检后按来源顺序生成非传递、最早保留者命中的去重报告。
 */
[[nodiscard]] base::Result<DuplicateReport> decide_duplicates(
    const std::vector<DuplicateCandidate> &candidates,
    DuplicatePolicy policy,
    const DuplicateLimits &limits);

} // namespace finch::document

#endif // DUPLICATE_DECISION_HPP
