/*
 * PROJECT : FINCH
 * FILE    : txt_reader.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-10
 * BRIEF   : 
 */

#include "finch/document/document.hpp"
#include <finch/document/txt_reader.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace finch::document {
// 仅在当前源文件内可见
namespace {

/*
 * source形如"rfc/rfc40.txt"，取最后一段文件名，再去掉扩展名
 * 以'.'开头的文件名(".hidden")不去扩展名，避免结果变成空串
 */
std::string_view fallback_title(std::string_view source) {
    auto slash = source.rfind('/');
    auto name = (slash == std::string_view::npos) ? source : source.substr(slash + 1);
    auto dot = name.rfind('.');
    if (dot != std::string_view::npos && dot != 0) {
        name = name.substr(0, dot);
    }

    return name;
}

bool is_blank(std::string_view s) {
    for (char c : s) {
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f' && c != '\v') {
            return false;
        }
    }

    return true;
}

/*
 * '\r\n'和单独的'\r'统一成'\n' 
 * UTF-8多字节序里不含有0x0D/0X0A，对中文安全
 */
std::string normalized_body(std::string_view body) {
    std::string out;
    out.reserve(body.size());

    for (std::size_t i = 0; i < body.size(); ++i) {
        if (body[i] == '\r') {
            out.push_back('\n');
            // 若下一个字符是'\n'，就跳过
            if ((i + 1) < body.size() && body[i + 1] == '\n') {
                ++i;
            }
        } else {
            out.push_back(body[i]);
        }
    }
    return out;
}

} // namespace

TxtDocumentOutput read_txt(const TxtDocumentInput &input) {
    TxtDocumentOutput out;

    // NUL破坏后续所有按"无 NUL"合同工作的层，直接拒绝
    if (input.bytes.find('\0') != std::string::npos) {
        return out;
    }

    bool title_from_filename = false;
    std::string title;
    if (input.title && !is_blank(*input.title)) {
        title = *input.title;
    } else {
        title = std::string(fallback_title(input.source));
        title_from_filename = true;
    }

    out.document = Document{
        input.id, input.source, std::move(title), normalized_body(input.bytes), std::nullopt};
    out.title_from_filename = title_from_filename;

    return out;
}
}; // namespace finch::document
