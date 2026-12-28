/*
 * PROJECT : FINCH
 * FILE    : document_url.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 由托管前缀与相对路径生成文档链接
 */

#ifndef DOCUMENT_URL_HPP
#define DOCUMENT_URL_HPP

#include <cstddef>
#include <string>
#include <string_view>

namespace finch::document {

// base_url 的字节上限
inline constexpr std::size_t max_base_url_bytes = 2048;

/**
 * 校验托管前缀：非空、不超过 max_base_url_bytes、以 http:// 或 https:// 开头、
 * scheme 后至少有一个主机字节、不含空白和控制字符。
 */
[[nodiscard]] bool is_valid_base_url(std::string_view base_url) noexcept;

/**
 * 把 base_url 与相对路径 source 拼成链接。
 * source 按 '/' 切段，每段逐字节百分号编码，保留 RFC 3986 的 unreserved 字符（字母数字与 -._~），
 * 其余字节（含空格、非 ASCII、'#'、'?'、'%'、'+'）写成大写 %XX；'/' 保持为段分隔符。
 * base_url 若不以 '/' 结尾则补一个；调用者须先用 is_valid_base_url 校验。
 */
[[nodiscard]] std::string make_document_url(std::string_view base_url, std::string_view source);

} // namespace finch::document

#endif // DOCUMENT_URL_HPP
