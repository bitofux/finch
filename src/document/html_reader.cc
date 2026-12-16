/*
 * PROJECT : FINCH
 * FILE    : html_reader.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-15
 * BRIEF   : HTML文档读取器
 */
#include <finch/document/html_reader.hpp>

#include <string>
#include <string_view>
#include <utility>

#include <finch/document/html_document.hpp>
#include <finch/document/html_dom.hpp>

namespace finch::document {
namespace {
// 从逻辑来源名取得不包含扩展名的文件名
std::string_view fallback_title(std::string_view source) {
    const auto slash = source.rfind('/');
    auto name = slash == std::string_view::npos ? source : source.substr(slash + 1);

    const auto dot = name.rfind('.');
    if (dot != std::string_view::npos && dot != 0) {
        name = name.substr(0, dot);
    }

    return name;
}
} // namespace

HtmlPageResult extract_html_page(std::string_view html, std::uint64_t max_output_bytes) {
    if (max_output_bytes == 0) {
        return {std::nullopt, "HTML output limit must be positive"};
    }

    // 1. 解析HTML并取得DOM根节点
    auto parsed = parse_html_document(html);
    if (!parsed.document) {
        return {std::nullopt, std::move(parsed.error)};
    }

    auto *root = html_document_root(parsed.document.get());
    if (root == nullptr) {
        return {std::nullopt, "HTML document has no root element"};
    }

    // 2. 重定向页不再选择正文区或抽取内容
    if (is_redirect_page(root)) {
        HtmlPage page;
        page.region = "redirect";
        page.redirect = true;
        return {std::move(page), {}};
    }

    // 3. 按既定优先级选择唯一正文区
    const char *region_name = nullptr;
    auto *region = select_content_region(root, &region_name);
    if (region == nullptr || region_name == nullptr) {
        return {std::nullopt, "HTML document has no unique content region"};
    }

    // 4. 组装拥有型页面结果
    HtmlPage page;
    page.title = extract_title(region, root);
    page.url = extract_url(root);
    page.text = extract_text(region, max_output_bytes);
    page.region = region_name;

    return {std::move(page), {}};
}

HtmlDocumentOutput read_html(const HtmlDocumentInput &input, std::uint64_t max_output_bytes) {
    HtmlDocumentOutput output;

    // 1. 抽取整页信息
    auto extracted = extract_html_page(input.bytes, max_output_bytes);
    if (!extracted.page) {
        output.error = std::move(extracted.error);
        return output;
    }

    HtmlPage page = std::move(*extracted.page);
    output.region = page.region;
    output.redirect = page.redirect;

    // 2. 重定向页和无正文页不生成Document
    if (page.redirect) {
        return output;
    }

    if (page.text.empty()) {
        output.error = "HTML document has no extractable body";
        return output;
    }

    // 3. 页面没有标题时回退到来源文件名
    if (page.title.empty()) {
        page.title = std::string{fallback_title(input.source)};
        output.title_from_filename = true;
    }

    if (page.title.empty()) {
        output.error = "HTML document has no usable title";
        return output;
    }

    // 4. 将空URL转换成nullopt并组装Document
    std::optional<std::string> url;
    if (!page.url.empty()) {
        url = std::move(page.url);
    }

    output.document = Document{
        input.id, input.source, std::move(page.title), std::move(page.text), std::move(url)};

    return output;
}
}; // namespace finch::document
