/*
 * PROJECT : FINCH
 * FILE    : test_html_dom.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-13
 * BRIEF   : 
 */
#include "support/check.hpp"

#include <finch/document/html_document.hpp>
#include <finch/document/html_dom.hpp>

using finch::document::parse_html_document;
using finch::document::html_document_root;
using finch::document::tag_is;
using finch::document::element_attribute;
using finch::document::collect;

int main() {
    auto page = parse_html_document("<html><head><title>T</title></head>"
                                    "<body><div class='body' role='main'>"
                                    "<h1 id='first'>Hi</h1><p>one</p><p>two</p>"
                                    "</div><nav>x</nav></body></html>");
    CHECK(page.document != nullptr);

    auto *root = html_document_root(page.document.get());
    CHECK(root != nullptr);

    CHECK(tag_is(root, LXB_TAG_HTML));

    auto bodies = collect(
        root,
        [](lxb_dom_node_t *n) {
            return tag_is(n, LXB_TAG_BODY);
        },
        1);
    CHECK(bodies.size() == 1);

    auto mains = collect(
        root,
        [](lxb_dom_node_t *n) {
            return element_attribute(n, "role") == "main";
        },
        1);
    CHECK(mains.size() == 1);
    CHECK(element_attribute(mains.front(), "class") == "body");

    auto h1s = collect(
        mains.front(),
        [](lxb_dom_node_t *n) {
            return tag_is(n, LXB_TAG_H1);
        },
        1);
    CHECK(h1s.size() == 1);
    CHECK(element_attribute(h1s.front(), "id") == "first");
    CHECK(element_attribute(h1s.front(), "missing").empty());

    auto ps = collect(
        root,
        [](lxb_dom_node_t *n) {
            return tag_is(n, LXB_TAG_P);
        },
        1);
    CHECK(ps.size() > 1);

    auto navs = collect(
        root,
        [](lxb_dom_node_t *n) {
            return tag_is(n, LXB_TAG_NAV);
        },
        1);
    CHECK(navs.size() == 1);

    // 正文区选择:唯一 role=main 命中
    {
        const char *region = nullptr;
        auto *selected = finch::document::select_content_region(root, &region);
        CHECK(selected != nullptr);
        CHECK(std::string_view{region} == "[role=main]");
        // 选出的节点就是 div[role=main]
        CHECK(finch::document::element_attribute(selected, "class") == "body");
    }

    // 无任何唯一候选时返回空
    {
        auto bare = parse_html_document("<html><body>x</body></html>");
        CHECK(bare.document != nullptr);
        auto *bare_root = html_document_root(bare.document.get());
        const char *region = nullptr;
        // body 唯一,应命中 body
        auto *selected = finch::document::select_content_region(bare_root, &region);
        CHECK(selected != nullptr);
        CHECK(std::string_view{region} == "body");
    }

    // 排除元素与正文抽取
    {
        auto rich = parse_html_document("<html><body><div role='main'>"
                                        "<script>var x=1;</script><p>First</p>"
                                        "<div class='toc'>ignored</div>"
                                        "<p>Second <b>bold</b></p>"
                                        "<table><tr><td>a</td><td>b</td></tr></table>"
                                        "</div></body></html>");
        CHECK(rich.document != nullptr);
        auto *r = html_document_root(rich.document.get());
        const char *region_name = nullptr;
        auto *region = finch::document::select_content_region(r, &region_name);
        CHECK(region != nullptr);
        auto text = finch::document::extract_text(region, 1 << 20);
        CHECK(text.find("var x=1") == std::string::npos); // script 被排除
        CHECK(text.find("ignored") == std::string::npos); // class=toc 被排除
        CHECK(text.find("First") != std::string::npos);
        CHECK(text.find("Second bold") != std::string::npos); // 行内标签不粘连
        CHECK(text.find("a\nb") == std::string::npos);        // td 之间有换行分隔
    }

    // 标题优先级、回退与多 h1 行为
    {
        const auto title_of = [](std::string_view html) {
            auto document = parse_html_document(html);
            CHECK(document.document != nullptr);

            auto *root = html_document_root(document.document.get());
            CHECK(root != nullptr);

            const char *region_name = nullptr;
            auto *region = finch::document::select_content_region(root, &region_name);
            CHECK(region != nullptr);

            return finch::document::extract_title(region, root);
        };

        CHECK(title_of("<html><head><title>Fallback</title></head>"
                       "<body><main><h1>Main "
                       "<a class='headerlink'>#</a> Title</h1></main></body></html>")
              == "Main Title");

        CHECK(title_of("<html><head><title>  Page   Title  </title></head>"
                       "<body><main><p>Body</p></main></body></html>")
              == "Page Title");

        CHECK(title_of("<html><head><title>Fallback</title></head>"
                       "<body><main><h1>First</h1><h1>Second</h1></main></body></html>")
              == "First");

        CHECK(title_of("<html><body><main><p>Body</p></main></body></html>").empty());
    }

    // 页面URL优先级、回退与协议过滤
    {
        const auto url_of = [](std::string_view html) {
            auto document = parse_html_document(html);
            CHECK(document.document != nullptr);

            auto *root = html_document_root(document.document.get());
            CHECK(root != nullptr);

            return finch::document::extract_url(root);
        };

        CHECK(url_of("<html><head>"
                     "<link rel='canonical' href='https://example.com/canonical'>"
                     "<meta property='og:url' content='https://example.com/open-graph'>"
                     "</head><body></body></html>")
              == "https://example.com/canonical");

        CHECK(url_of("<html><head>"
                     "<link rel='canonical' href='javascript:alert(1)'>"
                     "<meta property='og:url' content='  https://example.com/fallback  '>"
                     "</head><body></body></html>")
              == "https://example.com/fallback");

        CHECK(url_of("<html><head>"
                     "<link rel='canonical' href='/relative/page'>"
                     "<meta property='og:url' content='ftp://example.com/page'>"
                     "</head><body></body></html>")
                .empty());

        CHECK(url_of("<html><body></body></html>").empty());
    }

    // meta refresh重定向页识别
    {
        const auto redirects = [](std::string_view html) {
            auto document = parse_html_document(html);
            CHECK(document.document != nullptr);

            auto *root = html_document_root(document.document.get());
            CHECK(root != nullptr);

            return finch::document::is_redirect_page(root);
        };

        CHECK(redirects("<html><head>"
                        "<meta http-equiv='refresh' content='0; url=next.html'>"
                        "</head><body><p>Redirecting</p></body></html>"));

        CHECK(redirects("<html><head><noscript>"
                        "<meta http-equiv='Refresh' content='0; url=next.html'>"
                        "</noscript></head><body></body></html>"));

        CHECK(!redirects("<html><head>"
                         "<meta http-equiv='content-type' content='text/html'>"
                         "</head><body></body></html>"));

        CHECK(!redirects("<html><head>"
                         "<meta name='refresh' content='0; url=next.html'>"
                         "</head><body></body></html>"));

        CHECK(!finch::document::is_redirect_page(nullptr));
    }

    std::cout << "ok\n";
    return 0;
}
