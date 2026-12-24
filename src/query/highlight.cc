/*
 * PROJECT : FINCH
 * FILE    : highlight.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 关键词高亮 
 */

#include <finch/query/highlight.hpp>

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

base::Result<Highlight> fail(std::string context, std::string message) {
    return base::Result<Highlight>::failure({std::move(message), std::move(context)});
}

// 把五个HTML特殊ASCII字节映射为实体，其余字节原样返回空视图
std::string_view entity(char byte) noexcept {
    switch (byte) {
        case '&':
            return "&amp;";
        case '<':
            return "&lt;";
        case '>':
            return "&gt;";
        case '"':
            return "&quot;";
        case '\'':
            return "&#39;";
        default:
            return {};
    }
}

} // namespace

base::Result<Highlight> make_highlight(
    const Query &query, std::string_view text, const HighlightLimits &limits) {
    // 1. 六项预算必须为正
    if (limits.max_text_bytes == 0 || limits.max_query_terms == 0 || limits.max_query_bytes == 0
        || limits.max_match_pairs == 0 || limits.max_spans == 0 || limits.max_output_bytes == 0) {
        return fail("highlight.limits", "highlight requires six positive limits");
    }

    // 2. 移空查询不能生成高亮
    if (query.empty()) {
        return fail("highlight.query", "moved-from query cannot generate a highlight");
    }

    // 3. 输入文字字节预算、UTF-8 与 NUL 校验
    const auto text_bytes = static_cast<std::uint64_t>(text.size());
    if (text_bytes > limits.max_text_bytes) {
        return fail("highlight.text_bytes", "text exceeds byte budget");
    }
    const auto invalid = utf8::find_invalid(text.begin(), text.end());
    if (invalid != text.end()) {
        return fail(
            "highlight.utf8", "invalid UTF-8 at byte " + std::to_string(invalid - text.begin()));
    }
    const auto nul = text.find('\0');
    if (nul != text.npos) {
        return fail("highlight.nul", "NUL at byte " + std::to_string(nul));
    }

    // 4. 查询词数、词键字节预算，并累计查询键标量总数
    const auto &terms = query.frequencies().terms;
    const auto term_count = static_cast<std::uint64_t>(terms.size());
    if (term_count > limits.max_query_terms) {
        return fail("highlight.query_terms", "query unique term count exceeds budget");
    }
    std::uint64_t key_bytes = 0;
    std::uint64_t key_points = 0;
    for (const auto &term : terms) {
        const auto size = static_cast<std::uint64_t>(term.first.size());
        if (size > limits.max_query_bytes - key_bytes) {
            return fail("highlight.query_bytes", "query key bytes exceed budget");
        }
        key_bytes += size;
        key_points += scalar_count(term.first);
    }

    // 5. 匹配工作预算：N * Q
    const auto n = scalar_count(text);
    if (n > limits.max_match_pairs / key_points) {
        return fail("highlight.work", "text and query matching work exceeds budget");
    }

    // 6. 解码原文和查询键为折叠后的标量序列，记录标量边界的字节偏移
    Points body;
    std::vector<std::size_t> boundaries{0};
    auto it = text.begin();
    while (it != text.end()) {
        body.push_back(fold_ascii(utf8::next(it, text.end())));
        boundaries.push_back(static_cast<std::size_t>(it - text.begin()));
    }
    std::vector<Points> keys;
    keys.reserve(terms.size());
    for (const auto &term : terms) {
        keys.push_back(decode_folded(term.first));
    }

    // 7. 逐个标量位置找命中，取最远结束位置；重叠或相邻区间在线合并
    Highlight result;
    for (std::size_t i = 0; i < body.size(); ++i) {
        std::size_t end = i;
        for (const auto &key : keys) {
            if (key.size() > body.size() - i) {
                continue;
            }
            if (std::equal(key.begin(),
                    key.end(),
                    body.begin() + static_cast<Points::difference_type>(i))) {
                end = std::max(end, i + key.size());
            }
        }
        if (end == i) {
            continue;
        }

        const auto start_byte = static_cast<std::uint64_t>(boundaries[i]);
        const auto end_byte = static_cast<std::uint64_t>(boundaries[end]);
        if (!result.spans.empty()
            && start_byte <= result.spans.back().byte_offset + result.spans.back().byte_length) {
            auto &last = result.spans.back();
            last.byte_length = std::max(last.byte_length, end_byte - last.byte_offset);
        } else {
            if (result.spans.size() >= limits.max_spans) {
                return fail("highlight.spans", "merged highlight span count exceeds budget");
            }
            result.spans.push_back({start_byte, end_byte - start_byte});
        }
    }

    // 8. 先在分配前完整计算转义后 HTML 字节数（原文字节 + 实体 + 每个区间 13 字节标签）
    std::uint64_t output_bytes = 0;
    for (const char byte : text) {
        const auto escaped = entity(byte);
        const auto length =
            escaped.empty() ? std::uint64_t{1} : static_cast<std::uint64_t>(escaped.size());
        if (length > limits.max_output_bytes - output_bytes) {
            return fail("highlight.output_bytes", "escaped HTML exceeds byte budget");
        }
        output_bytes += length;
    }
    for (std::size_t s = 0; s < result.spans.size(); ++s) {
        if (13 > limits.max_output_bytes - output_bytes) {
            return fail("highlight.output_bytes", "escaped HTML with tags exceeds byte budget");
        }
        output_bytes += 13;
    }

    // 9. 生成 HTML 片段
    result.html.reserve(static_cast<std::size_t>(output_bytes));
    std::size_t span_index = 0;
    for (std::size_t b = 0; b < text.size(); ++b) {
        if (span_index < result.spans.size() && b == result.spans[span_index].byte_offset) {
            result.html += "<mark>";
        }
        const auto escaped = entity(text[b]);
        if (escaped.empty()) {
            result.html.push_back(text[b]);
        } else {
            result.html += escaped;
        }
        if (span_index < result.spans.size()
            && b + 1
                   == result.spans[span_index].byte_offset + result.spans[span_index].byte_length) {
            result.html += "</mark>";
            ++span_index;
        }
    }

    return base::Result<Highlight>::success(std::move(result));
}

} // namespace finch::query
