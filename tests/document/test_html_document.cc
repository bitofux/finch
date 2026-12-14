/*
 * PROJECT : FINCH
 * FILE    : test_html_document.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-12
 * BRIEF   : 
 */
#include "support/check.hpp"

#include <string_view>

#include <finch/document/html_document.hpp>

using finch::document::parse_html_document;

int main() {
    {
        auto result = parse_html_document("<html><body><p>Hello</p></body></html>");

        CHECK(result.document != nullptr);
        CHECK(result.error.empty());
        CHECK(lxb_html_document_body_element(result.document.get()) != nullptr);
    }

    {
        auto result = parse_html_document("<p>unclosed");

        CHECK(result.document != nullptr);
        CHECK(result.error.empty());
    }

    {
        const std::string_view html{"a\0b", 3};
        auto result = parse_html_document(html);

        CHECK(result.document == nullptr);
        CHECK(!result.error.empty());
    }

    {
        auto result = parse_html_document("");

        CHECK(result.document != nullptr);
        CHECK(result.error.empty());
    }

    return 0;
}
