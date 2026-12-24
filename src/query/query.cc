/*
 * PROJECT : FINCH
 * FILE    : query.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 查询模型 
 */

#include <finch/query/query.hpp>

#include <type_traits>
#include <utility>

namespace finch::query {

Query::Query(finch::text::DocumentTermFrequencies frequencies, QueryOptions options)
    : frequencies_(std::move(frequencies)), options_(options) {}

Query::Query(Query &&other) noexcept
    : frequencies_(std::move(other.frequencies_)), options_(other.options_) {
    static_assert(std::is_nothrow_move_constructible_v<finch::text::DocumentTermFrequencies>);

    // 容器移动后内容未指定，清空源对象，使移空源保持一致的空状态
    other.frequencies_.terms.clear();
    other.frequencies_.total_tokens = 0;
}

base::Result<Query> Query::from_text(std::string_view input,
    const finch::text::TextPipeline &pipeline,
    QueryOptions options,
    const QueryLimits &limits) {
    // 1. 校验选项：条数预算、模式、请求条数
    if (limits.max_top_k == 0) {
        return base::Result<Query>::failure(
            {"query top_k budget must be positive", "query.limits"});
    }
    if (options.mode != QueryMode::all && options.mode != QueryMode::any) {
        return base::Result<Query>::failure({"query mode must be all or any", "query.mode"});
    }
    if (options.top_k == 0 || options.top_k > limits.max_top_k) {
        return base::Result<Query>::failure(
            {"requested top_k exceeds query budget", "query.top_k"});
    }

    // 2. 复用共享文本管线分析查询文字
    auto analysis = pipeline.analyze(input, limits.text);
    if (!analysis) {
        return base::Result<Query>::failure(std::move(analysis).error());
    }

    // 3. 过滤后没有有效词则不是合法查询
    if (analysis.value().tf.terms.empty()) {
        return base::Result<Query>::failure({"query contains no effective terms", "query.empty"});
    }

    // 4. 只移交词频，不保存原文和分词序列
    return base::Result<Query>::success(Query{std::move(analysis.value().tf), options});
}

const finch::text::DocumentTermFrequencies &Query::frequencies() const & noexcept {
    return frequencies_;
}

} // namespace finch::query
