/*
 * PROJECT : FINCH
 * FILE    : html_document.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-12
 * BRIEF   : 
 */

#include <finch/document/html_document.hpp>

#include <utility>

namespace finch::document {
// 自定义删除器HtmlDocumentDeleter的实现
void HtmlDocumentDeleter::operator()(lxb_html_document_t *document) const noexcept {
    if (document != nullptr) {
        // 调用destroy函数销毁DOM树，并忽略函数返回值
        static_cast<void>(lxb_html_document_destroy(document));
    }
}

// HTML解析
HtmlParseResult parse_html_document(std::string_view html) {
    // 判断HTML字节中是否包含'\0'字符
    if (html.find('\0') != std::string::npos) {
        return {nullptr, "HTML contains NUL"};
    }

    // 去掉UTF-8 BOM
    if (html.size() >= 3 && html.substr(0, 3) == "\xef\xbb\xbf") {
        // html向后移动三个字节
        html.remove_prefix(3);
    }

    // 创建lexbor文档
    HtmlDocument document{lxb_html_document_create()};
    if (!document) {
        return {nullptr, "cannot create HTML document"};
    }

    // 准备传给后续C API的字节指针UTF-8 中文可能一个字符占 3 字节，这里传的是字节数，正符合 lexbor API 要求。
    const auto *bytes = reinterpret_cast<const lxb_char_t *>(html.empty() ? "" : html.data());

    // 调用lexbor解析函数进行解析
    lxb_status_t status = lxb_html_document_parse(document.get(), bytes, html.size());

    // 判断status是否为LXB_STATUS_OK
    if (status != LXB_STATUS_OK) {
        return {nullptr, "connot parse HTML document"};
    }

    // 返回成功结果
    return {std::move(document), {}};
}

} // namespace finch::document
