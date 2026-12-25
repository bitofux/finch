/*
 * PROJECT : FINCH
 * FILE    : json_writer.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 简单json输出器 
 */

#ifndef JSON_WRITER_HPP
#define JSON_WRITER_HPP

#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace finch::cli {

/**
 * 受字节上限约束的 JSON 文本拼接器。
 */
class JsonWriter final {
public:
    explicit JsonWriter(std::uint64_t limit) : limit_(limit) {}

    // 追加原样文本（已经是合法JSON片段）
    bool raw(std::string_view value) {
        return append(value);
    }

    // 追加JSON字符串，转义引号、反斜杠和控制字符
    bool string(std::string_view value) {
        if (!append("\"")) {
            return false;
        }
        for (const char c : value) {
            const auto u = static_cast<unsigned char>(c);
            if (c == '"') {
                if (!append("\\\"")) {
                    return false;
                }
            } else if (c == '\\') {
                if (!append("\\\\")) {
                    return false;
                }
            } else if (u < 0x20) {
                constexpr char hex[] = "0123456789abcdef";
                const char esc[6] = {'\\', 'u', '0', '0', hex[u >> 4U], hex[u & 15U]};
                if (!append(std::string_view{esc, 6})) {
                    return false;
                }
            } else {
                if (!append({&c, 1})) {
                    return false;
                }
            }
        }
        return append("\"");
    }

    // 追加uint64
    bool integer(std::uint64_t value) {
        return append(std::to_string(value));
    }

    // 追加有限的double值
    bool score(double value) {
        if (!std::isfinite(value)) {
            return false;
        }
        std::array<char, 32> buffer{};
        const auto result = std::to_chars(
            buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::general, 17);
        return append(
            std::string_view{buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data())});
    }

    // 追加布尔
    bool boolean(bool value) {
        return append(value ? "true" : "false");
    }

    // 追加null
    bool null() {
        return append("null");
    }

    bool ok() const noexcept {
        return ok_;
    }

    const std::string &bytes() const noexcept {
        return bytes_;
    }

private:
    bool append(std::string_view value) {
        if (!ok_ || value.size() > limit_ - bytes_.size()) {
            ok_ = false;
            return false;
        }
        bytes_.append(value);
        return true;
    }

    std::uint64_t limit_; // 字节上限
    std::string bytes_;   // 已写的JSON
    bool ok_ = true;      // 是否未超限
};

} // namespace finch::cli

#endif // JSON_WRITER_HPP
