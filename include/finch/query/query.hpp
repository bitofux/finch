/*
 * PROJECT : FINCH
 * FILE    : query.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 查询模型
 */

#ifndef QUERY_HPP
#define QUERY_HPP

#include <cstdint>
#include <string_view>

#include <finch/base/result.hpp>
#include <finch/text/term_frequency.hpp>
#include <finch/text/text_pipeline.hpp>

namespace finch::query {

/**
 * 查询模式：all要求每个有效词都命中，any要求至少一个命中。
 */
enum class QueryMode {
    all, // AND
    any  // OR
};

/**
 * 查询选项；默认OR、10条，不解释查询文字里的AND/OR运算符。
 */
struct QueryOptions final {
    QueryMode mode = QueryMode::any; // 查询模式
    std::uint64_t top_k = 10;        // 请求返回条数，须在[1, max_top_k]内
};

/**
 * 查询的两项预算，均须为正数，等于上限合法。
 */
struct QueryLimits final {
    finch::text::TextPipelineLimits text; // 文本分析三阶段的预算
    std::uint64_t max_top_k = 0;          // 允许的top_k上限
};

/**
 * 拥有规范化、分词、停用过滤后的查询词频和选项，不保存原文或管线引用。
 */
class Query final {
public:
    Query(const Query &) = default;
    Query(Query &&other) noexcept;
    Query &operator=(const Query &) = delete;
    Query &operator=(Query &&) = delete;
    ~Query() noexcept = default;

    /**
     * 校验选项后复用共享文本管线，把查询文本变成拥有型查询。
     */
    [[nodiscard]] static base::Result<Query> from_text(std::string_view input,
        const finch::text::TextPipeline &pipeline,
        QueryOptions options,
        const QueryLimits &limits);

    /**
     * 借用拥有的查询词频。
     */
    [[nodiscard]] const finch::text::DocumentTermFrequencies &frequencies() const & noexcept;
    const finch::text::DocumentTermFrequencies &frequencies() const && = delete;

    /**
     * 返回查询模式。
     */
    [[nodiscard]] QueryMode mode() const noexcept {
        return options_.mode;
    }

    /**
     * 返回请求的返回条数。
     */
    [[nodiscard]] std::uint64_t top_k() const noexcept {
        return options_.top_k;
    }

    /**
     * 判断是否为移动后留下的空查询。
     */
    [[nodiscard]] bool empty() const noexcept {
        return frequencies_.terms.empty();
    }

private:
    Query(finch::text::DocumentTermFrequencies frequencies, QueryOptions options);

    finch::text::DocumentTermFrequencies frequencies_; // 拥有的查询词频，唯一词键按UTF-8字节序
    QueryOptions options_;                             // 已校验的查询选项
};

} // namespace finch::query

#endif // QUERY_HPP
