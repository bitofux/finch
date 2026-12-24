/*
 * PROJECT : FINCH
 * FILE    : inverted_index.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 倒排索引
 */

#ifndef INVERTED_INDEX_HPP
#define INVERTED_INDEX_HPP

#include <cstdint>
#include <optional>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/result.hpp>
#include <finch/base/term_id.hpp>
#include <finch/index/lexicon.hpp>
#include <finch/index/posting.hpp>
#include <finch/text/term_frequency.hpp>

namespace finch::index {

/**
 * 一条索引输入：搜索集合中的文档身份和完整单文档TF。
 */
struct IndexDocument final {
    base::DocumentId document_id;                     // 本批唯一的文档身份
    finch::text::DocumentTermFrequencies frequencies; // 单文档词频，空表须总数为0
};

/**
 * 单篇文档的值统计。
 */
struct DocumentStatistics final {
    base::DocumentId document_id;     // 对应输入文档身份
    std::uint64_t total_tokens = 0;   // 过滤后的TF总和
    std::uint64_t distinct_terms = 0; // 唯一词数，等于该文档贡献的Posting数
};

/**
 * 显式搜索集合的语料统计。
 */
struct CorpusStatistics final {
    std::uint64_t documents = 0;      // N，包含显式选入的空文档
    std::uint64_t total_tokens = 0;   // 所有文档TF总和
    std::uint64_t total_postings = 0; // 所有唯一(词,文档)关系数，等于各词DF之和
};

/**
 * 倒排索引的九项预算，均须为正数，等于上限合法。
 */
struct InvertedIndexLimits final {
    LexiconLimits lexicon;                   // 搜索词表五项预算
    std::uint64_t max_documents = 0;         // 输入文档条数，含空文档
    std::uint64_t max_document_tokens = 0;   // 单篇文档TF总和上限
    std::uint64_t max_total_tokens = 0;      // 全库TF总和上限
    std::uint64_t max_postings_per_term = 0; // 每个词的Posting条数上限，即DF上限
};

/**
 * 倒排索引：拥有搜索词表、按TermId对齐的Posting列表、按DocumentId递增的文档统计和语料统计。
 */
class InvertedIndex final {
public:
    InvertedIndex(const InvertedIndex &) = delete;
    InvertedIndex &operator=(const InvertedIndex &) = delete;
    InvertedIndex(InvertedIndex &&other) noexcept;
    InvertedIndex &operator=(InvertedIndex &&other) noexcept;

    /**
     * 完整校验全部输入后一次构建确定性的倒排索引；失败时不返回部分索引。
     */
    [[nodiscard]] static base::Result<InvertedIndex> build(
        const std::vector<IndexDocument> &documents, const InvertedIndexLimits &limits);

    /**
     * 借用本索引的搜索词表。
     */
    [[nodiscard]] const Lexicon &lexicon() const & noexcept {
        return lexicon_;
    }

    const Lexicon &lexicon() const && = delete;

    /**
     * 借用按DocumentId递增的文档统计。
     */
    [[nodiscard]] const std::vector<DocumentStatistics> &documents() const & noexcept {
        return documents_;
    }

    const std::vector<DocumentStatistics> &documents() const && = delete;

    /**
     * 借用某个词的Posting列表；未知TermId返回nullptr。
     */
    [[nodiscard]] const PostingList *postings(base::TermId term) const & noexcept;
    const PostingList *postings(base::TermId) const && = delete;

    /**
     * 按文档ID二分查找该文档的统计；未知文档返回nullptr。
     */
    [[nodiscard]] const DocumentStatistics *document(base::DocumentId document) const & noexcept;
    const DocumentStatistics *document(base::DocumentId) const && = delete;

    /**
     * 返回某个词的DF，即Posting列表长度；未知词返回nullopt。
     */
    [[nodiscard]] std::optional<std::uint64_t> document_frequency(base::TermId term) const noexcept;

    /**
     * 返回独立的语料统计值。
     */
    [[nodiscard]] CorpusStatistics statistics() const noexcept {
        return statistics_;
    }

private:
    InvertedIndex(Lexicon lexicon,
        std::vector<PostingList> postings,
        std::vector<DocumentStatistics> documents,
        CorpusStatistics statistics) noexcept;

    Lexicon lexicon_;                           // 搜索词表；下标即TermId
    std::vector<PostingList> postings_;         // 与词表等长对齐的Posting列表
    std::vector<DocumentStatistics> documents_; // 按DocumentId递增的文档统计
    CorpusStatistics statistics_;               // 语料统计
};

} // namespace finch::index

#endif // INVERTED_INDEX_HPP
