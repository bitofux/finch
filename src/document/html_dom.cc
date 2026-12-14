/*
 * PROJECT : FINCH
 * FILE    : html_dom.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-13
 * BRIEF   : 
 */
#include <finch/document/html_dom.hpp>
#include <lexbor/tag/const.h>

namespace finch::document {
lxb_dom_node_t *html_document_root(lxb_html_document_t *document) noexcept {
    if (document == nullptr) {
        return nullptr;
    }

    return lxb_dom_interface_node(lxb_dom_document_element(&document->dom_document));
}

bool tag_is(lxb_dom_node_t *node, lxb_tag_id_t id) noexcept {
    return node != nullptr && node->type == LXB_DOM_NODE_TYPE_ELEMENT && node->ns == LXB_NS_HTML
           && node->local_name == id;
}

std::string_view element_attribute(lxb_dom_node_t *node, std::string_view name) noexcept {
    if (node == nullptr || node->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        return {};
    }

    std::size_t length = 0;
    const lxb_char_t *value = lxb_dom_element_get_attribute(lxb_dom_interface_element(node),
        reinterpret_cast<const lxb_char_t *>(name.data()),
        name.size(),
        &length);

    if (value == nullptr) {
        return {};
    }

    return std::string_view{reinterpret_cast<const char *>(value), length};
}

namespace {
// 判断元素是否带有role="main"属性(选择器 [role=main])
bool role_is_main(lxb_dom_node_t *node) noexcept {
    return element_attribute(node, "role") == "main";
}

// 判断元素是否为指定标签(供模板化的collect使用)
bool tag_main(lxb_dom_node_t *node) noexcept {
    return tag_is(node, LXB_TAG_MAIN);
}

bool tag_article(lxb_dom_node_t *node) noexcept {
    return tag_is(node, LXB_TAG_ARTICLE);
}

bool tag_body(lxb_dom_node_t *node) noexcept {
    return tag_is(node, LXB_TAG_BODY);
}
} // namespace

lxb_dom_node_t *select_content_region(lxb_dom_node_t *root, const char **region_name) noexcept {
    if (root == nullptr || region_name == nullptr) {
        return nullptr;
    }

    // 四个候选选择器，按优先级排列
    struct Candidate {
        const char *name;
        bool (*match)(lxb_dom_node_t *);
    };

    const Candidate candidates[] = {{"main", tag_main},
        {"[role=main]", role_is_main},
        {"article", tag_article},
        {"body", tag_body}};

    // 逐个尝试，取第一个恰好匹配的
    for (const auto &val : candidates) {
        auto found = collect(
            root,
            [&val](lxb_dom_node_t *n) {
                return val.match(n);
            },
            1);
        if (found.size() == 1) {
            *region_name = val.name;
            return found.front();
        }
    }

    return nullptr;
}
} // namespace finch::document
