/*
 * PROJECT : FINCH
 * FILE    : weighted_index.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : TF-IDF权重索引
 */

#ifndef WEIGHTED_INDEX_HPP
#define WEIGHTED_INDEX_HPP

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/result.hpp>
#include <finch/base/term_id.hpp>
#include <finch/index/inverted_index.hpp>

namespace finch::index {

/**
 * 权重策略版本：TF 为原始次数，IDF=1+ln((N+1)/(DF+1))，每篇 L2 归一化。
 */
inline constexpr std::uint32_t weight_policy_version = 1;

/**
 * 权重导出文本格式版本。
 */
inline constexpr std::uint32_t weight_serialization_version = 1;

/**
 * 权重构建的三项预算，均须为正数，等于上限合法。
 */
struct WeightLimits final {
    std::uint64_t max_documents = 0; // 原始索引中的文档数 N，包括空文档
    std::uint64_t max_terms = 0;     // 搜索词表条数
    std::uint64_t max_postings = 0;  // 全库词-文档关系总数
};

/**
 * 序列化输出的字节预算，须为正数，等于上限合法。
 */
struct WeightSerializationLimits final {
    std::uint64_t max_bytes = 0; // 完整导出文本的字节数上限
};

/**
 * 平滑IDF：1 + ln((N+1)/(DF+1))；要求 1 <= DF <= N。
 */
[[nodiscard]] base::Result<double> smoothed_idf(std::uint64_t documents, std::uint64_t frequency);

/**
 * 拥有原始倒排索引和按词/Posting对齐的TF-IDF归一化权重。
 */
class WeightedIndex final {
public:
    WeightedIndex(const WeightedIndex &) = delete;
    WeightedIndex &operator=(const WeightedIndex &) = delete;
    WeightedIndex(WeightedIndex &&other) noexcept;
    WeightedIndex &operator=(WeightedIndex &&other) noexcept;

    /**
     * 接管完整倒排索引，计算IDF、文档L2范数和归一化权重，一次发布结果。
     */
    [[nodiscard]] static base::Result<WeightedIndex> build(
        InvertedIndex input, const WeightLimits &limits);

    /**
     * 借用原始倒排索引。
     */
    [[nodiscard]] const InvertedIndex &raw_index() const & noexcept {
        return raw_;
    }

    const InvertedIndex &raw_index() const && = delete;

    /**
     * 借用某个词的归一化权重数组，与该词Posting列表逐位置对齐；未知词返回nullptr。
     */
    [[nodiscard]] const std::vector<double> *weights(base::TermId term) const & noexcept;
    const std::vector<double> *weights(base::TermId) const && = delete;

    /**
     * 取某个词的IDF；未知词返回nullopt。
     */
    [[nodiscard]] std::optional<double> inverse_document_frequency(
        base::TermId term) const noexcept;

    /**
     * 取某篇文档的未归一化L2范数；空文档为0，未知文档返回nullopt。
     */
    [[nodiscard]] std::optional<double> document_norm(base::DocumentId document) const noexcept;

    /**
     * 导出拥有型规范文本；固定字段顺序、LF结尾、与locale无关。
     */
    [[nodiscard]] base::Result<std::string> serialize(
        const WeightSerializationLimits &limits) const;

private:
    WeightedIndex(InvertedIndex raw,
        std::vector<double> idfs,
        std::vector<std::vector<double>> weights,
        std::vector<double> norms) noexcept;

    InvertedIndex raw_;                        // 拥有的原始倒排索引
    std::vector<double> idfs_;                 // 按TermId对齐的IDF
    std::vector<std::vector<double>> weights_; // 每词按Posting位置对齐的归一化权重
    std::vector<double> norms_;                // 按文档位置对齐的未归一化L2范数
};

} // namespace finch::index

#endif // WEIGHTED_INDEX_HPP
