/*
 * PROJECT : FINCH
 * FILE    : scalars.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 标量匹配辅助函数
 */

#ifndef SCALARS_HPP
#define SCALARS_HPP

#include <cstdint>
#include <string_view>
#include <vector>

#include <utf8.h>

namespace finch::query::detail {

using Points = std::vector<std::uint32_t>;

// 仅把 ASCII A-Z 折成小写，其余码点保持不变
inline std::uint32_t fold_ascii(std::uint32_t point) noexcept {
    return point >= 'A' && point <= 'Z' ? point + ('a' - 'A') : point;
}

// 统计已校验 UTF-8 字符串的 Unicode 标量数
inline std::uint64_t scalar_count(std::string_view bytes) {
    std::uint64_t count = 0;
    auto it = bytes.begin();
    while (it != bytes.end()) {
        (void)utf8::next(it, bytes.end());
        ++count;
    }
    return count;
}

// 把已校验 UTF-8 解成折叠后的标量序列
inline Points decode_folded(std::string_view bytes) {
    Points points;
    auto it = bytes.begin();
    while (it != bytes.end()) {
        points.push_back(fold_ascii(utf8::next(it, bytes.end())));
    }
    return points;
}

} // namespace finch::query::detail

#endif // SCALARS_HPP
