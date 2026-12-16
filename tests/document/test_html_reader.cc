/*
 * PROJECT : FINCH
 * FILE    : test_html_reader.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-15
 * BRIEF   :  
 */
#include "support/check.hpp"

#include <cstdint>
#include <string>

#include <finch/base/document_id.hpp>
#include <finch/document/html_reader.hpp>

using finch::base::DocumentId;
using finch::document::extract_html_page;
using finch::document::read_html;

int main() {
    constexpr std::uint64_t limit = 1 << 20;

    // 1. 组装标题、URL、正文和正文区
    {
        const std::string html = "<html><head>"
                                 "<title>Fallback</title>"
                                 "<link rel='canonical' href='https://example.com/page'>"
                                 "</head><body><nav>Navigation</nav><main>"
                                 "<h1>Main <a class='headerlink'>#</a> Title</h1>"
                                 "<p>First paragraph.</p><aside>Sidebar</aside>"
                                 "</main></body></html>";

        auto result = extract_html_page(html, limit);

        CHECK(result.page.has_value());
        CHECK(result.error.empty());
        CHECK(result.page->title == "Main Title");
        CHECK(result.page->url == "https://example.com/page");
        CHECK(result.page->text.find("First paragraph.") != std::string::npos);
        CHECK(result.page->text.find("Navigation") == std::string::npos);
        CHECK(result.page->text.find("Sidebar") == std::string::npos);
        CHECK(result.page->region == "main");
        CHECK(!result.page->redirect);
    }

    // 2. 缺少页面标题时回退到来源文件名
    {
        auto output = read_html({DocumentId{7},
                                    "guide/no-title.html",
                                    "<html><body><main><p>Body text</p></main></body></html>"},
            limit);

        CHECK(output.document.has_value());
        CHECK(output.title_from_filename);
        CHECK(output.document->id_.value() == 7);
        CHECK(output.document->source_ == "guide/no-title.html");
        CHECK(output.document->title_ == "no-title");
        CHECK(output.document->content_ == "Body text");
        CHECK(!output.document->url_.has_value());
        CHECK(output.region == "main");
    }

    // 3. meta refresh页面不生成Document
    {
        auto output = read_html({DocumentId{8},
                                    "redirect.html",
                                    "<html><head><meta http-equiv='Refresh' "
                                    "content='0; url=next.html'></head>"
                                    "<body><p>Redirecting</p></body></html>"},
            limit);

        CHECK(!output.document.has_value());
        CHECK(output.redirect);
        CHECK(output.region == "redirect");
        CHECK(output.error.empty());
    }

    // 4. NUL输入和空正文不生成Document
    {
        auto invalid = read_html({DocumentId{9}, "invalid.html", std::string{"a\0b", 3}}, limit);

        CHECK(!invalid.document.has_value());
        CHECK(!invalid.error.empty());

        auto empty = read_html({DocumentId{10},
                                   "empty.html",
                                   "<html><body><script>1</script><nav>x</nav></body></html>"},
            limit);

        CHECK(!empty.document.has_value());
        CHECK(!empty.error.empty());
    }

    // 5. 输出上限必须为正
    {
        auto result = extract_html_page("<html><body>x</body></html>", 0);

        CHECK(!result.page.has_value());
        CHECK(!result.error.empty());
    }

    std::cout << "ok\n";
    return 0;
}
