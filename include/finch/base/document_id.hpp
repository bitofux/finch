/*
 * PROJECT : FINCH
 * FILE    : document_id.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-09
 * BRIEF   : 文档id类型
 */

#ifndef DOCUMENT_ID_HPP
#define DOCUMENT_ID_HPP

#include <cstdint>

namespace finch::base {
class DocumentId {
public:
    explicit constexpr DocumentId(std::uint64_t value) noexcept : value_{value} {}

    constexpr std::uint64_t value() const noexcept {
        return value_;
    }

    // == != < 比较运算符全局函数重载
    friend constexpr bool operator==(DocumentId a, DocumentId b) noexcept {
        return a.value_ == b.value_;
    }

    friend constexpr bool operator!=(DocumentId a, DocumentId b) noexcept {
        return a.value_ != b.value_;
    }

    friend constexpr bool operator<(DocumentId a, DocumentId b) noexcept {
        return a.value_ < b.value_;
    }

private:
    std::uint64_t value_;
};
} // namespace finch::base

#endif // DOCUMENT_ID_HPP
