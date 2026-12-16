/*
 * PROJECT : FINCH
 * FILE    : html_reader.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-15
 * BRIEF   : HTML文档读取器
 */

#ifndef HTML_READER_HPP
#define HTML_READER_HPP

#include <cstdint>
#include <optional>
#include <string_view>
#include <string>

#include <finch/base/document_id.hpp>
#include <finch/document/document.hpp>

namespace finch::document {
struct HtmlPage {
    std::string title;     // h1或者title提供的页面标题，缺失时为空
    std::string url;       //  canonical或og:url提供的HTTP(S)链接，缺失时为空
    std::string text;      // 从选定正文区域选中的纯文本
    std::string region;    // main、[role=main]、article、body或redirect
    bool redirect = false; // 页面是否包含meta refresh重定向声明
};

struct HtmlPageResult {
    std::optional<HtmlPage> page; // 解析成功时持有页面结果
    std::string error;            // 解析失败的原因
};

struct HtmlDocumentInput {
    base::DocumentId id; // 扫描阶段分配的文档编号
    std::string source;  // 相对语料目录的逻辑来源名称
    std::string bytes;   // HTML的原始字节
};

struct HtmlDocumentOutput {
    std::optional<Document> document; // 成功且正文非空时持有文档
    std::string error;                // 未生成文档时的原因
    std::string region;               // 选中的正文区域或redirect
    bool title_from_filename = false; // 标题是否回退到文件名
    bool redirect = false;            // 是否因meta refresh而跳过
};

/**
 * 解析完整HTML页面并抽取标题、URL、正文区和正文。
 */
HtmlPageResult extract_html_page(std::string_view html, std::uint64_t max_output_bytes);

/**
 * 将HTML输入转换为可进入语料库的Document。
 */
HtmlDocumentOutput read_html(const HtmlDocumentInput &input, std::uint64_t max_output_bytes);
} // namespace finch::document
#endif // HTML_READER_HPP
