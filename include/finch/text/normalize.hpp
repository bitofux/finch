/*
 * PROJECT : FINCH
 * FILE    : normalize.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : 文本规范化
 */

#ifndef NORMALIZE_HPP
#define NORMALIZE_HPP

#include <cstdint>
#include <string>
#include <string_view>

#include <finch/base/result.hpp>

namespace finch::text {

/**
 * 规范化的两项字节预算，均须为正数，等于上限合法。
 */
struct NormalizationLimits final {
    std::uint64_t max_input_bytes = 0;  // 输入UTF-8字节上限，在校验和输出分配之前检查
    std::uint64_t max_output_bytes = 0; // 输出UTF-8字节上限，在分配输出之前整体预算
};

/**
 * 严格校验UTF-8，折叠Unicode空白，将ASCII大写转为小写，返回拥有型文本。
 * 非ASCII字符和标点原样保留，不做NFC归一化。
 */
[[nodiscard]] base::Result<std::string> normalize_utf8(
    std::string_view input, const NormalizationLimits &limits);

} // namespace finch::text

#endif // NORMALIZE_HPP
