/*
 * PROJECT : FINCH
 * FILE    : summary.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 动态摘要 
 */

#include <finch/query/summary.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <utf8.h>

#include "scalars.hpp"

namespace finch::query {
namespace {

using detail::decode_folded;
using detail::fold_ascii;
using detail::Points;
using detail::scalar_count;

base::Result<Summary> fail(std::string context, std::string message) {
    return base::Result<Summary>::failure({std::move(message), std::move(context)});
}

} // namespace

base::Result<Summary> make_summary(const Query &query,
    std::string_view content,
    SummaryOptions options,
    const SummaryLimits &limits) {
    // 1. 五项预算必须为正
    if (limits.max_content_bytes == 0 || limits.max_query_terms == 0 || limits.max_query_bytes == 0
        || limits.max_match_pairs == 0 || limits.max_window_scalars == 0) {
        return fail("summary.limits", "summary requires five positive limits");
    }

    // 2. 校验窗口选项
    if (options.window_scalars == 0 || options.window_scalars > limits.max_window_scalars
        || options.leading_context_scalars >= options.window_scalars) {
        return fail("summary.options",
            "window must be positive within budget and leading context smaller than window");
    }

    // 3. 移空查询不能生成摘要
    if (query.empty()) {
        return fail("summary.query", "moved-from query cannot generate a summary");
    }

    // 4. 正文字节预算、UTF-8 与 NUL 校验
    const auto content_bytes = static_cast<std::uint64_t>(content.size());
    if (content_bytes > limits.max_content_bytes) {
        return fail("summary.content_bytes", "content exceeds byte budget");
    }
    const auto invalid = utf8::find_invalid(content.begin(), content.end());
    if (invalid != content.end()) {
        return fail(
            "summary.utf8", "invalid UTF-8 at byte " + std::to_string(invalid - content.begin()));
    }
    const auto nul = content.find('\0');
    if (nul != content.npos) {
        return fail("summary.nul", "NUL at byte " + std::to_string(nul));
    }

    // 5. 查询词数与词键字节预算，并累计查询键标量总数
    const auto &terms = query.frequencies().terms;
    const auto term_count = static_cast<std::uint64_t>(terms.size());
    if (term_count > limits.max_query_terms) {
        return fail("summary.query_terms", "query unique term count exceeds budget");
    }
    std::uint64_t key_bytes = 0;
    std::uint64_t key_points = 0;
    for (const auto &term : terms) {
        const auto size = static_cast<std::uint64_t>(term.first.size());
        if (size > limits.max_query_bytes - key_bytes) {
            return fail("summary.query_bytes", "query key bytes exceed budget");
        }
        key_bytes += size;
        key_points += scalar_count(term.first);
    }

    // 6. 完整匹配工作预算：N * Q
    const auto n = scalar_count(content);
    if (n > limits.max_match_pairs / key_points) {
        return fail("summary.work", "content and query matching work exceeds budget");
    }

    // 7. 解码正文和查询键为折叠后的标量序列，记录每个标量边界的字节偏移
    Points body;
    std::vector<std::size_t> boundaries{0};
    auto it = content.begin();
    while (it != content.end()) {
        body.push_back(fold_ascii(utf8::next(it, content.end())));
        boundaries.push_back(static_cast<std::size_t>(it - content.begin()));
    }
    std::vector<Points> keys;
    keys.reserve(terms.size());
    for (const auto &term : terms) {
        keys.push_back(decode_folded(term.first));
    }

    // 8. 找正文中最早的查询词键子串位置
    std::size_t hit = 0;
    bool matched = false;
    for (std::size_t i = 0; i < body.size() && !matched; ++i) {
        for (const auto &key : keys) {
            if (key.size() > body.size() - i) {
                continue;
            }
            std::size_t j = 0;
            while (j < key.size() && body[i + j] == key[j]) {
                ++j;
            }
            if (j == key.size()) {
                hit = i;
                matched = true;
                break;
            }
        }
    }

    // 9. 按窗口规则计算起点和终点（标量下标）
    const auto width = static_cast<std::size_t>(std::min(n, options.window_scalars));
    const auto leading = static_cast<std::size_t>(std::min(n, options.leading_context_scalars));
    const auto desired = matched && hit > leading ? hit - leading : std::size_t{0};
    const auto start = std::min(desired, body.size() - width);
    const auto end = start + width;

    // 10. 按标量边界切回原文字节，组装结果
    Summary result{
        std::string{content.substr(boundaries[start], boundaries[end] - boundaries[start])},
        static_cast<std::uint64_t>(boundaries[start]),
        matched,
        start != 0,
        end != body.size()};
    return base::Result<Summary>::success(std::move(result));
}

} // namespace finch::query
