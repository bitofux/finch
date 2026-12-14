/*
 * PROJECT : FINCH
 * FILE    : html_dom.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-13
 * BRIEF   : 
 */

#ifndef HTML_DOM_HPP
#define HTML_DOM_HPP

#include <cstddef>
#include <lexbor/dom/interfaces/node.h>
#include <string_view>
#include <vector>

#include <lexbor/html/html.h>
#include <lexbor/dom/dom.h>

namespace finch::document {
// 返回lexbor文档的根节点
lxb_dom_node_t *html_document_root(lxb_html_document_t *document) noexcept;

// 判断node是不是HTML命名空间标签编号为id的元素
bool tag_is(lxb_dom_node_t *node, lxb_tag_id_t id) noexcept;

// 返回元素属性值
std::string_view element_attribute(lxb_dom_node_t *node, std::string_view name) noexcept;

// 按条件收集元素，模板函数需写定义
template <typename Match>
std::vector<lxb_dom_node_t *> collect(lxb_dom_node_t *root, Match match, std::size_t cap) {
    // 存放命中的节点
    std::vector<lxb_dom_node *> found;

    // 显式栈，将root节点入栈
    std::vector<lxb_dom_node_t *> stack{root};

    while (!stack.empty() && found.size() <= cap) {
        // 取出栈顶元素
        lxb_dom_node_t *node = stack.back();
        // 弹出栈顶元素
        stack.pop_back();

        if (node->type == LXB_DOM_NODE_TYPE_ELEMENT && match(node)) {
            found.push_back(node);
        }

        // 沿着第一个孩子 -> 下一个兄弟链，把当前节点的全部孩子按顺序收集到children
        std::vector<lxb_dom_node_t *> children;
        for (lxb_dom_node_t *child = node->first_child; child != nullptr; child = child->next) {
            children.push_back(child);
        }

        // 将收集到的这些孩子节点入栈；若按照第一个孩子 -> 最后一个孩子的顺序遍历
        // 那么入栈的时候就需要先入最后一个孩子，最后入第一个孩子
        stack.insert(stack.end(), children.rbegin(), children.rend());
    }

    return found;
}

// 在全树中选择正文区域根节点，按照优先级尝试main / [role=main] / article / body
// 取第一个恰好一个匹配的候选，成功返回命中元素并写入region_name；四个候选都不唯一返回nullptr
lxb_dom_node_t *select_content_region(lxb_dom_node_t *root, const char **region_name) noexcept;
} // namespace finch::document

#endif // HTML_DOM_HPP
