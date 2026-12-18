/*
 * PROJECT : FINCH
 * FILE    : lexicon.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 词表与推荐词表
 */

#ifndef LEXICON_HPP
#define LEXICON_HPP

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <finch/base/result.hpp>
#include <finch/base/term_id.hpp>
#include <finch/text/term_frequency.hpp>

namespace finch::index {

inline constexpr std::uint32_t lexicon_policy_version = 1;

/**
 * 词表构建的五项预算，均须为正数，等于上限合法。
 */
struct LexiconLimits final {
    std::uint64_t max_input_terms = 0;      // 输入词条数，重复词逐次计入
    std::uint64_t max_input_bytes = 0;      // 输入词键字节总和，重复词逐次计入
    std::uint64_t max_term_bytes = 0;       // 每个词键的UTF-8字节数
    std::uint64_t max_distinct_terms = 0;   // 去重后的唯一词数，也限制TermId数量
    std::uint64_t max_vocabulary_bytes = 0; // 去重后唯一词键的字节总和
};

/**
 * 只读词表：按UTF-8字节序排序去重的词项列表，下标即TermId。
 */
class Lexicon final {
public:
    Lexicon(const Lexicon &) = delete;
    Lexicon &operator=(const Lexicon &) = delete;

    Lexicon(Lexicon &&other) noexcept;
    Lexicon &operator=(Lexicon &&other) noexcept;

    /**
     * 完整校验词键后排序去重并拥有复制，不隐式规范化或过滤。
     */
    [[nodiscard]] static base::Result<Lexicon> build(
        const std::vector<std::string_view> &terms, const LexiconLimits &limits);

    /**
     * 精确字节二分查找；未知词返回nullopt，不校验查询词。
     */
    [[nodiscard]] std::optional<base::TermId> find(std::string_view term) const;

    /**
     * 按TermId借用词键；未知ID返回nullopt。
     */
    [[nodiscard]] std::optional<std::string_view> term(base::TermId id) const & noexcept;
    std::optional<std::string_view> term(base::TermId) const && = delete;

    /**
     * 借用按TermId排列的完整词表。
     */
    [[nodiscard]] const std::vector<std::string> &terms() const & noexcept {
        return terms_;
    }

    const std::vector<std::string> &terms() const && = delete;

private:
    explicit Lexicon(std::vector<std::string> terms) noexcept : terms_(std::move(terms)) {}

    std::vector<std::string> terms_; // 唯一拥有型词键；下标即本词表的TermId
};

/**
 * 推荐字符索引：Unicode标量按数值排序，每个词内重复字符只贡献一条递增的TermId。
 */
using CharacterIndex = std::map<char32_t, std::vector<base::TermId>>;

/**
 * 推荐词典的九项预算，均须为正数，等于上限合法。
 */
struct RecommendationDictionaryLimits final {
    LexiconLimits lexicon;                 // 推荐词表五项预算
    std::uint64_t max_documents = 0;       // 允许的文档交付次数
    std::uint64_t max_total_tokens = 0;    // 允许的全部累计出现次数
    std::uint64_t max_characters = 0;      // 字符索引中不同字符的数量
    std::uint64_t max_character_links = 0; // 字符与TermId的关系总数
};

/**
 * 推荐词典：独立的推荐词表、按TermId对齐的累计次数和字符索引，不含DocumentId。
 */
class RecommendationDictionary final {
public:
    RecommendationDictionary(const RecommendationDictionary &) = delete;
    RecommendationDictionary &operator=(const RecommendationDictionary &) = delete;

    RecommendationDictionary(RecommendationDictionary &&other) noexcept;
    RecommendationDictionary &operator=(RecommendationDictionary &&other) noexcept;

    /**
     * 校验累计表并生成确定性的推荐词表、频次数组和字符索引。
     */
    [[nodiscard]] static base::Result<RecommendationDictionary> build(
        const text::RecommendationFrequencies &frequencies,
        const RecommendationDictionaryLimits &limits);

    /**
     * 借用本词典的词表，所有者移动/赋值/析构后失效。
     */
    [[nodiscard]] const Lexicon &lexicon() const & noexcept {
        return lexicon_;
    }

    const Lexicon &lexicon() const && = delete;

    /**
     * 借用按TermId排列的推荐累计次数，与词表等长。
     */
    [[nodiscard]] const std::vector<std::uint64_t> &frequencies() const & noexcept {
        return frequencies_;
    }

    const std::vector<std::uint64_t> &frequencies() const && = delete;

    /**
     * 借用按标量数值排序的字符索引。
     */
    [[nodiscard]] const CharacterIndex &characters() const & noexcept {
        return characters_;
    }

    const CharacterIndex &characters() const && = delete;

    /**
     * 查询指定TermId的推荐累计次数；未知ID返回nullopt。
     */
    [[nodiscard]] std::optional<std::uint64_t> frequency(base::TermId id) const noexcept;

    /**
     * 已交付文档次数；空文档也计一次，不是搜索去重后的文档数。
     */
    [[nodiscard]] std::uint64_t documents() const noexcept {
        return documents_;
    }

    /**
     * 全部累计出现次数，等于frequencies之和；不是DF。
     */
    [[nodiscard]] std::uint64_t total_tokens() const noexcept {
        return total_tokens_;
    }

private:
    RecommendationDictionary(Lexicon lexicon,
        std::vector<std::uint64_t> frequencies,
        CharacterIndex characters,
        std::uint64_t documents,
        std::uint64_t total_tokens) noexcept;

    Lexicon lexicon_;                        // 拥有推荐词表；与搜索词表完全独立
    std::vector<std::uint64_t> frequencies_; // 按TermId排列的推荐累计次数
    CharacterIndex characters_;              // 字符到TermId列表的映射，无文档身份
    std::uint64_t documents_;                // 已验证的交付文档次数
    std::uint64_t total_tokens_;             // 已验证的累计出现次数总和
};

} // namespace finch::index

#endif // LEXICON_HPP
