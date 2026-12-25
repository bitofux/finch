/*
 * PROJECT : FINCH
 * FILE    : decimal.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 规范十进制文本替换
 */

#ifndef DECIMAL_HPP
#define DECIMAL_HPP

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>

namespace finch::base {

/**
 * 把 uint64 转成规范十进制文本：无前导零（0 就是 "0"），不依赖 locale。
 */
[[nodiscard]] inline std::string decimal(std::uint64_t value) {
    std::array<char, 20> bytes{};
    const auto result = std::to_chars(bytes.data(), bytes.data() + bytes.size(), value);
    return {bytes.data(), static_cast<std::size_t>(result.ptr - bytes.data())};
}

/**
 * 严格解析规范十进制 uint64：非空、仅数字、无正负号、无多余前导零、不溢出。
 */
[[nodiscard]] inline bool parse_decimal(std::string_view text, std::uint64_t &out) noexcept {
    if (text.empty() || (text.size() > 1 && text.front() == '0') || text.front() < '0'
        || text.front() > '9') {
        return false;
    }
    const auto result = std::from_chars(text.data(), text.data() + text.size(), out);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

} // namespace finch::base

#endif // DECIMAL_HPP
