/*
 * PROJECT : FINCH
 * FILE    : text_pipeline.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 文本分析管线
 */

#ifndef TEXT_PIPELINE_HPP
#define TEXT_PIPELINE_HPP

#include <memory>
#include <string_view>

#include <finch/base/result.hpp>
#include <finch/text/normalize.hpp>
#include <finch/text/stop_words.hpp>
#include <finch/text/term_frequency.hpp>
#include <finch/text/tokenizer.hpp>

namespace finch::text {

/**
 * 一次分析的各阶段预算，共13项，均须为正数，等于上限合法。
 */
struct TextPipelineLimits final {
    NormalizationLimits normalization; // 规范化：原文与规范化输出的字节上限
    TokenizationLimits tokenization;   // 分词：规范化输入与未过滤token的预算
    TokenAnalysisLimits analysis;      // 停用词与词频：未过滤输入、保留输出和词表的预算
};

/**
 * 固定持有一个分词器和停用词集合，按规范化、分词、过滤停用词并统计词频的顺序处理文字。
 * 不可复制和移动，通过unique_ptr转移所有权。
 */
class TextPipeline final {
public:
    /**
     * 接管已准备好的分词器和停用词集合；分词器为空时返回失败(diagnostics).
     */
    [[nodiscard]] static base::Result<std::unique_ptr<TextPipeline>> create(
        std::unique_ptr<Tokenizer> tokenizer, StopWords stopwords);

    ~TextPipeline() noexcept = default;
    TextPipeline(const TextPipeline &) = delete;
    TextPipeline &operator=(const TextPipeline &) = delete;
    TextPipeline(TextPipeline &&) = delete;
    TextPipeline &operator=(TextPipeline &&) = delete;

    /**
     * 先检查全部13项预算，再依次规范化、分词、过滤停用词并统计单文档词频。
     * 各阶段的失败原因原样返回，不做包装。
     */
    [[nodiscard]] base::Result<TokenAnalysis> analyze(
        std::string_view input, const TextPipelineLimits &limits) const;

private:
    TextPipeline(std::unique_ptr<Tokenizer> tokenizer, StopWords stopwords);

    std::unique_ptr<Tokenizer> tokenizer_; // 拥有分词器；基类指针的多态析构会释放派生资源
    StopWords stopwords_;                  // 拥有停用词集合，精确匹配，不借用外部存储
};

} // namespace finch::text

#endif // TEXT_PIPELINE_HPP
