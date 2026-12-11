/*
 * PROJECT : FINCH
 * FILE    : test_lexbor.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-11
 * BRIEF   : 
 */

#include <cstddef>

#include "../support/check.hpp"
#include <lexbor/html/html.h>

int main() {
    const char html[] = "<html><body><p>Hello lexbor </p></body></html>";

    // 创建lexbor文档对象
    lxb_html_document_t *document = lxb_html_document_create();
    CHECK(document != nullptr);

    // 调用解析器
    const lxb_status_t status = lxb_html_document_parse(
        document, reinterpret_cast<const lxb_char_t *>(html), sizeof(html) - 1);
    CHECK(status == LXB_STATUS_OK);

    // 销毁对象
    lxb_html_document_destroy(document);

    return 0;
}
