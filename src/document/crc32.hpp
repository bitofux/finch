/*
 * PROJECT : FINCH
 * FILE    : crc32.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : CRC-32内部工具
 */

#ifndef CRC32_HPP
#define CRC32_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace finch::document::detail {

// 计算CRC-32/ISO-HDLC，跳过[skip_begin, skip_end)的字节
inline std::uint32_t crc32_skip(
    std::string_view bytes, std::size_t skip_begin, std::size_t skip_end) noexcept {
    std::uint32_t crc = 0xffffffffU;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i >= skip_begin && i < skip_end) {
            continue;
        }
        crc ^= static_cast<unsigned char>(bytes[i]);
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1U) ^ ((crc & 1U) ? 0xedb88320U : 0U);
        }
    }
    return crc ^ 0xffffffffU;
}

} // namespace finch::document::detail

#endif // CRC32_HPP
