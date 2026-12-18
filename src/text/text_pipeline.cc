/*
 * PROJECT : FINCH
 * FILE    : text_pipeline.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 文本分析管线 
 */
#include <finch/text/text_pipeline.hpp>

#include <memory>
#include <string_view>
#include <utility>

namespace finch::text {

TextPipeline::TextPipeline(std::unique_ptr<Tokenizer> tokenizer, StopWords stopwords)
    : tokenizer_(std::move(tokenizer)), stopwords_(std::move(stopwords)) {}

base::Result<std::unique_ptr<TextPipeline>> TextPipeline::create(
    std::unique_ptr<Tokenizer> tokenizer, StopWords stopwords) {
    // 空分词器不能通过虚函数调用，必须在这里拒绝
    if (!tokenizer) {
        return base::Result<std::unique_ptr<TextPipeline>>::failure(
            {"tokenizer must not be null", "pipeline.tokenizer"});
    }

    // 私有构造函数不能由make_unique访问；new的返回值立即交给unique_ptr管理
    return base::Result<std::unique_ptr<TextPipeline>>::success(std::unique_ptr<TextPipeline>(
        new TextPipeline(std::move(tokenizer), std::move(stopwords))));
}

base::Result<TokenAnalysis> TextPipeline::analyze(
    std::string_view input, const TextPipelineLimits &limits) const {
    const auto &n = limits.normalization;
    const auto &t = limits.tokenization;
    const auto &a = limits.analysis;

    // 1. 先检查全部13项预算，避免空输入或上游失败掩盖下游的零预算配置错误
    if (n.max_input_bytes == 0 || n.max_output_bytes == 0 || t.max_input_bytes == 0
        || t.max_tokens == 0 || t.max_token_bytes == 0 || t.max_output_bytes == 0
        || a.max_input_tokens == 0 || a.max_input_bytes == 0 || a.max_token_bytes == 0
        || a.max_output_tokens == 0 || a.max_output_bytes == 0 || a.max_distinct_terms == 0
        || a.max_vocabulary_bytes == 0) {
        return base::Result<TokenAnalysis>::failure(
            {"all stage budgets must be positive", "pipeline.limits"});
    }

    // 2. 规范化；失败原因原样返回
    auto normalized = normalize_utf8(input, n);
    if (!normalized) {
        return base::Result<TokenAnalysis>::failure(std::move(normalized).error());
    }

    // 3. 分词；normalized只在本次同步调用期间存活，不保存视图
    auto tokens = tokenizer_->tokenize(normalized.value(), t);
    if (!tokens) {
        return base::Result<TokenAnalysis>::failure(std::move(tokens).error());
    }

    // 4. 过滤停用词并统计词频
    return analyze_tokens(tokens.value(), stopwords_, a);
}
} // namespace finch::text
