/*
 * PROJECT : FINCH
 * FILE    : highlight.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 关键词高亮
 */

#ifndef HIGHLIGHT_HPP
#define HIGHLIGHT_HPP

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <finch/base/result.hpp>
#include <finch/query/query.hpp>

namespace finch::query {

/**
 * 原文命中的字节区间，起点和终点都在Unicode标量边界上。
 */
struct HighlightSpan final {
    std::uint64_t byte_offset = 0; // 0基原文字节起点
    std::uint64_t byte_length = 0; // 正的原文字节长度
};

/**
 * 高亮的六项预算，均须为正数，等于上限合法。
 */
struct HighlightLimits final {
    std::uint64_t max_text_bytes = 0;   // 完整输入文字的字节上限
    std::uint64_t max_query_terms = 0;  // 唯一查询词数上限
    std::uint64_t max_query_bytes = 0;  // 唯一查询词键累计字节上限
    std::uint64_t max_match_pairs = 0;  // 文字标量数 N 乘查询键总标量数 Q 的上限
    std::uint64_t max_spans = 0;        // 合并后的命中区间数上限
    std::uint64_t max_output_bytes = 0; // 最终HTML字节上限，含实体和mark标签
};

/**
 * 高亮结果：拥有型HTML片段和对应的原文命中区间。
 */
struct Highlight final {
    std::string html;                 // 原文转义后插入固定mark标签的HTML片段
    std::vector<HighlightSpan> spans; // 有序、互不重叠且不相邻的原文命中区间
};

/**
 * 按查询的全部唯一词键在原文中查找命中，合并区间后生成转义HTML。
 */
[[nodiscard]] base::Result<Highlight> make_highlight(
    const Query &query, std::string_view text, const HighlightLimits &limits);

} // namespace finch::query

#endif // HIGHLIGHT_HPP
