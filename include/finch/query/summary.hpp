/*
 * PROJECT : FINCH
 * FILE    : summary.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 动态摘要
 */

#ifndef SUMMARY_HPP
#define SUMMARY_HPP

#include <cstdint>
#include <string>
#include <string_view>

#include <finch/base/result.hpp>
#include <finch/query/query.hpp>

namespace finch::query {

/**
 * 摘要窗口选项；长度按 Unicode 标量计，不是字节或词数。
 */
struct SummaryOptions final {
    std::uint64_t window_scalars = 160;         // 窗口标量长度，须为正且不超预算
    std::uint64_t leading_context_scalars = 40; // 命中前的期望上下文标量数，须小于窗口
};

/**
 * 摘要的五项预算，均须为正数，等于上限合法。
 */
struct SummaryLimits final {
    std::uint64_t max_content_bytes = 0;  // 完整正文的UTF-8字节上限
    std::uint64_t max_query_terms = 0;    // 唯一查询词数上限
    std::uint64_t max_query_bytes = 0;    // 唯一查询词键累计字节上限
    std::uint64_t max_match_pairs = 0;    // 正文标量数 N 乘查询键总标量数 Q 的上限
    std::uint64_t max_window_scalars = 0; // 请求窗口标量长度上限
};

/**
 * 摘要结果：独立拥有的正文连续窗口及其元数据。
 */
struct Summary final {
    std::string text;                     // 原文窗口，保留大小写、换行和空白
    std::uint64_t source_byte_offset = 0; // text在完整正文中的起始字节偏移
    bool matched = false;                 // 完整正文是否含任一查询词键子串
    bool truncated_before = false;        // 正文是否有未返回的前缀
    bool truncated_after = false;         // 正文是否有未返回的后缀
};

/**
 * 在最早查询词命中位置周围截取标量窗口；无命中取正文开头。
 */
[[nodiscard]] base::Result<Summary> make_summary(const Query &query,
    std::string_view content,
    SummaryOptions options,
    const SummaryLimits &limits);

} // namespace finch::query

#endif // SUMMARY_HPP
