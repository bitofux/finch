/*
 * PROJECT : FINCH
 * FILE    : document_url.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 由托管前缀与相对路径生成文档链接实现
 */

#include <finch/document/document_url.hpp>

namespace finch::document {

namespace {

bool starts_with(std::string_view text, std::string_view prefix) noexcept {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

// RFC 3986 unreserved：字母、数字与 - . _ ~
bool is_unreserved(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'
           || c == '.' || c == '_' || c == '~';
}

} // namespace

bool is_valid_base_url(std::string_view base_url) noexcept {
    if (base_url.empty() || base_url.size() > max_base_url_bytes) {
        return false;
    }
    std::size_t scheme = 0;
    if (starts_with(base_url, "http://")) {
        scheme = 7;
    } else if (starts_with(base_url, "https://")) {
        scheme = 8;
    } else {
        return false;
    }
    if (base_url.size() == scheme) {
        return false;
    }
    for (const char raw : base_url) {
        const auto c = static_cast<unsigned char>(raw);
        // 拒绝空白、控制字符（含 DEL）；非 ASCII 字节交给调用者的编码约定，这里不放行
        if (c <= 0x20 || c >= 0x7F) {
            return false;
        }
    }
    return true;
}

std::string make_document_url(std::string_view base_url, std::string_view source) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string url(base_url);
    if (url.empty() || url.back() != '/') {
        url.push_back('/');
    }
    for (const char raw : source) {
        const auto c = static_cast<unsigned char>(raw);
        if (c == '/' || is_unreserved(c)) {
            url.push_back(raw);
        } else {
            url.push_back('%');
            url.push_back(hex[c >> 4U]);
            url.push_back(hex[c & 0x0FU]);
        }
    }
    return url;
}

} // namespace finch::document
