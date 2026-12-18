/*
 * PROJECT : FINCH
 * FILE    : term_id.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 词项id类型
 */

#ifndef TERM_ID_HPP
#define TERM_ID_HPP

#include <cstdint>

namespace finch::base {
class TermId {
public:
    explicit constexpr TermId(std::uint64_t value) noexcept : value_{value} {}

    constexpr std::uint64_t value() const noexcept {
        return value_;
    }

    friend constexpr bool operator==(TermId a, TermId b) noexcept {
        return a.value_ == b.value_;
    }

    friend constexpr bool operator!=(TermId a, TermId b) noexcept {
        return a.value_ != b.value_;
    }

    friend constexpr bool operator<(TermId a, TermId b) noexcept {
        return a.value_ < b.value_;
    }

private:
    std::uint64_t value_;
};
} // namespace finch::base

#endif // TERM_ID_HPP
