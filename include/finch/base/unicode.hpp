/*
 * PROJECT : FINCH
 * FILE    : unicode.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : Unicode基础判断
 */

#ifndef UNICODE_HPP
#define UNICODE_HPP

#include <cstdint>

namespace finch::base {
/*
 * 判断码点是否属于Unicode 15.1的White_Space属性，不依赖locale
 * 零宽字符和BOM不属于空白
 */
constexpr bool is_white_space(std::uint32_t point) noexcept {
    return (point >= 9U && point <= 13U) || point == 0x20U || point == 0x85U || point == 0xa0U
           || point == 0x1680U || (point >= 0x2000U && point <= 0x200aU) || point == 0x2028U
           || point == 0x2029U || point == 0x202fU || point == 0x205fU || point == 0x3000U;
}
} // namespace finch::base

#endif // UNICODE_HPP
