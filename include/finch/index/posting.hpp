/*
 * PROJECT : FINCH
 * FILE    : posting.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 倒排项
 */

#ifndef POSTING_HPP
#define POSTING_HPP

#include <cstdint>
#include <type_traits>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/result.hpp>

namespace finch::index {

/**
 * 一个词在一篇搜索文档中的原始出现次数。
 */
class Posting final {
public:
    Posting() = delete;
    constexpr Posting(const Posting &) noexcept = default;
    constexpr Posting(Posting &&) noexcept = default;
    constexpr Posting &operator=(const Posting &) noexcept = default;
    constexpr Posting &operator=(Posting &&) noexcept = default;

    /**
     * 由文档ID和正次数创建Posting；非整数、非正数次数返回失败。
     */
    template <typename From>
    [[nodiscard]] static base::Result<Posting> from_count(base::DocumentId document, From count) {
        static_assert(std::is_integral_v<From> && !std::is_same_v<From, bool>
                          && !std::is_const_v<From> && !std::is_volatile_v<From>,
            "posting count requires non-cv, non-bool integral types");

        // 1. 有符号数先拒绝负数和0；无符号数只拒绝0
        if constexpr (std::is_signed_v<From>) {
            if (count <= 0) {
                return base::Result<Posting>::failure(
                    {"term frequency must be positive", "posting.tf"});
            }
        } else {
            if (count == 0) {
                return base::Result<Posting>::failure(
                    {"term frequency must be positive", "posting.tf"});
            }
        }

        // 2. 转为uint64保存
        return base::Result<Posting>::success(Posting{document, static_cast<std::uint64_t>(count)});
    }

    /**
     * 取得文档身份。
     */
    [[nodiscard]] constexpr base::DocumentId document_id() const noexcept {
        return document_id_;
    }

    /**
     * 取得原始正次数。
     */
    [[nodiscard]] constexpr std::uint64_t term_frequency() const noexcept {
        return term_frequency_;
    }

    friend constexpr bool operator==(Posting lhs, Posting rhs) noexcept {
        return lhs.document_id_ == rhs.document_id_ && lhs.term_frequency_ == rhs.term_frequency_;
    }

    friend constexpr bool operator!=(Posting lhs, Posting rhs) noexcept {
        return !(lhs == rhs);
    }

private:
    constexpr Posting(base::DocumentId document, std::uint64_t count) noexcept
        : document_id_(document), term_frequency_(count) {}

    base::DocumentId document_id_; // 文档身份，由上游显式提供
    std::uint64_t term_frequency_; // 正次数
};

/**
 * 同一个词的拥有型可变列表，不保证有序或唯一，需通过 validate_posting_list 校验。
 */
using PostingList = std::vector<Posting>;

/**
 * PostingList 的条数预算，须为正数，等于上限合法。
 */
struct PostingListLimits final {
    std::uint64_t max_postings = 0; // 列表条数上限
};

/**
 * 校验列表按DocumentId严格递增且在条数预算内；不排序、不合并、不修改输入。
 */
[[nodiscard]] base::Result<void> validate_posting_list(
    const PostingList &postings, const PostingListLimits &limits);

} // namespace finch::index

#endif // POSTING_HPP
