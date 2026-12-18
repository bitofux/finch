/*
 * PROJECT : FINCH
 * FILE    : test_unicode.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : Unicode基础测试 
 */

#include "support/check.hpp"

#include <array>
#include <cstdint>

#include <finch/base/unicode.hpp>

using finch::base::is_white_space;

int main() {
    // 1. Unicode 15.1 White_Space 的全部 25 个码点
    constexpr std::array<std::uint32_t, 25> spaces{0x09,
        0x0a,
        0x0b,
        0x0c,
        0x0d,
        0x20,
        0x85,
        0xa0,
        0x1680,
        0x2000,
        0x2001,
        0x2002,
        0x2003,
        0x2004,
        0x2005,
        0x2006,
        0x2007,
        0x2008,
        0x2009,
        0x200a,
        0x2028,
        0x2029,
        0x202f,
        0x205f,
        0x3000};
    for (const auto point : spaces) {
        CHECK(is_white_space(point));
    }

    // 2. 相邻的非空白码点：零宽字符、BOM、控制字符和普通字符
    constexpr std::array<std::uint32_t, 10> others{
        0x08, 0x0e, 0x1c, 0x21, 0x41, 0x200b, 0x2060, 0xfeff, 0x180e, 0x4e2d};
    for (const auto point : others) {
        CHECK(!is_white_space(point));
    }

    std::cout << "ok\n";
    return 0;
}
