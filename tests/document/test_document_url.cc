/*
 * PROJECT : FINCH
 * FILE    : test_document_url.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 文档链接生成测试
 */

#include "../support/check.hpp"

#include <string>

#include <finch/document/document_url.hpp>

using finch::document::is_valid_base_url;
using finch::document::make_document_url;
using finch::document::max_base_url_bytes;

int main() {
    // 1. 前缀校验
    CHECK(is_valid_base_url("http://host/docs/"));
    CHECK(is_valid_base_url("https://host:8080/a/b"));
    CHECK(!is_valid_base_url(""));
    CHECK(!is_valid_base_url("http://"));
    CHECK(!is_valid_base_url("https://"));
    CHECK(!is_valid_base_url("ftp://host/"));
    CHECK(!is_valid_base_url("/docs/"));
    CHECK(!is_valid_base_url("http://ho st/"));
    CHECK(!is_valid_base_url(std::string("http://host/\n")));
    CHECK(!is_valid_base_url(std::string("http://host/\0x", 14)));
    CHECK(!is_valid_base_url("http://host/\xE4\xB8\xAD"));
    CHECK(is_valid_base_url("http://" + std::string(max_base_url_bytes - 7, 'a')));
    CHECK(!is_valid_base_url("http://" + std::string(max_base_url_bytes - 6, 'a')));

    // 2. 前缀带不带结尾斜杠结果相同；嵌套目录保留 '/' 分隔
    CHECK(make_document_url("http://h/docs/", "txt/rfc40.txt") == "http://h/docs/txt/rfc40.txt");
    CHECK(make_document_url("http://h/docs", "txt/rfc40.txt") == "http://h/docs/txt/rfc40.txt");
    CHECK(make_document_url("http://h", "a.txt") == "http://h/a.txt");
    CHECK(make_document_url("http://h/docs/", "a/b/c.html") == "http://h/docs/a/b/c.html");

    // 3. unreserved 原样保留
    CHECK(make_document_url("http://h/", "A-z_0.9~x") == "http://h/A-z_0.9~x");

    // 4. 空格、'#'、'?'、'%'、'+'、'&' 逐字节编码
    CHECK(make_document_url("http://h/", "a b.txt") == "http://h/a%20b.txt");
    CHECK(make_document_url("http://h/", "a#b?c.txt") == "http://h/a%23b%3Fc.txt");
    CHECK(make_document_url("http://h/", "100%.txt") == "http://h/100%25.txt");
    CHECK(make_document_url("http://h/", "c++&d.txt") == "http://h/c%2B%2B%26d.txt");

    // 5. 非 ASCII 按 UTF-8 字节编码，且只在段内编码
    CHECK(make_document_url("http://h/", "中/文.txt") == "http://h/%E4%B8%AD/%E6%96%87.txt");

    // 6. 空 source 只得到规范前缀
    CHECK(make_document_url("http://h/docs", "") == "http://h/docs/");

    std::cout << "ok\n";
    return 0;
}
