/*
 * PROJECT : FINCH
 * FILE    : html_document.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-12
 * BRIEF   : 
 */

#ifndef HTML_DOCUMENT_HPP
#define HTML_DOCUMENT_HPP

#include <memory>
#include <string>
#include <string_view>

#include <lexbor/html/html.h>

namespace finch::document {
struct HtmlDocumentDeleter {
    void operator()(lxb_html_document_t *document) const noexcept;
};

using HtmlDocument = std::unique_ptr<lxb_html_document_t, HtmlDocumentDeleter>;

struct HtmlParseResult {
    HtmlDocument document;
    std::string error;
};

HtmlParseResult parse_html_document(std::string_view html);
} // namespace finch::document

#endif // HTML_DOCUMENT_HPP
