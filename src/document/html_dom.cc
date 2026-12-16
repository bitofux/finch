/*
 * PROJECT : FINCH
 * FILE    : html_dom.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-13
 * BRIEF   : 
 */
#include <finch/document/html_dom.hpp>

#include <string>
#include <cctype>

namespace finch::document {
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

// 判断node是否为块级元素(前后需要换行分隔)
bool is_block_tag(lxb_dom_node_t *node) noexcept {
    if (!tag_is(node, LXB_TAG_ADDRESS) && !tag_is(node, LXB_TAG_ARTICLE)
        && !tag_is(node, LXB_TAG_ASIDE) && !tag_is(node, LXB_TAG_BLOCKQUOTE)
        && !tag_is(node, LXB_TAG_DIV) && !tag_is(node, LXB_TAG_DL) && !tag_is(node, LXB_TAG_DD)
        && !tag_is(node, LXB_TAG_DT) && !tag_is(node, LXB_TAG_FIELDSET)
        && !tag_is(node, LXB_TAG_FIGURE) && !tag_is(node, LXB_TAG_FIGCAPTION)
        && !tag_is(node, LXB_TAG_FOOTER) && !tag_is(node, LXB_TAG_FORM) && !tag_is(node, LXB_TAG_H1)
        && !tag_is(node, LXB_TAG_H2) && !tag_is(node, LXB_TAG_H3) && !tag_is(node, LXB_TAG_H4)
        && !tag_is(node, LXB_TAG_H5) && !tag_is(node, LXB_TAG_H6) && !tag_is(node, LXB_TAG_HEADER)
        && !tag_is(node, LXB_TAG_LI) && !tag_is(node, LXB_TAG_MAIN) && !tag_is(node, LXB_TAG_NAV)
        && !tag_is(node, LXB_TAG_OL) && !tag_is(node, LXB_TAG_P) && !tag_is(node, LXB_TAG_PRE)
        && !tag_is(node, LXB_TAG_SECTION) && !tag_is(node, LXB_TAG_TABLE)
        && !tag_is(node, LXB_TAG_TR) && !tag_is(node, LXB_TAG_UL)) {
        return false;
    }
    return true;
}

// 整页模式下按 class 值逐词匹配排除名单
bool has_excluded_class(lxb_dom_node_t *node) noexcept {
    const std::string_view value = element_attribute(node, "class");
    constexpr std::string_view names[] = {
        "headerlink", "navheader", "navfooter", "spirit-nav", "toc", "sidebar"};
    std::size_t begin = 0;
    while (begin < value.size()) {
        // 跳过空白,取一个完整 class 词
        while (
            begin < value.size() && std::isspace(static_cast<unsigned char>(value[begin])) != 0) {
            ++begin;
        }
        std::size_t end = begin;
        while (end < value.size() && std::isspace(static_cast<unsigned char>(value[end])) == 0) {
            ++end;
        }
        const auto token = value.substr(begin, end - begin);
        if (!token.empty()) {
            for (const auto name : names) {
                if (token == name) {
                    return true;
                }
            }
        }
        begin = end;
    }
    return false;
}

// 去掉属性值首尾的空白字符
std::string trim_attribute(std::string_view value) {
    std::size_t begin = 0;
    while (begin < value.size() && std::isspace(static_cast<unsigned char>(value[begin])) != 0) {
        ++begin;
    }

    std::size_t end = value.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1])) != 0) {
        --end;
    }

    return std::string{value.substr(begin, end - begin)};
}

// 只接受HTTP和HTTPS绝对URL
bool is_http_url(std::string_view value) noexcept {
    return value.rfind("http://", 0) == 0 || value.rfind("https://", 0) == 0;
}

// 按ASCII规则进行大小写不敏感比较
bool ascii_iequals(std::string_view left, std::string_view right) noexcept {
    if (left.size() != right.size()) {
        return false;
    }

    for (std::size_t i = 0; i < left.size(); ++i) {
        const auto lhs = static_cast<unsigned char>(left[i]);
        const auto rhs = static_cast<unsigned char>(right[i]);

        if (std::tolower(lhs) != std::tolower(rhs)) {
            return false;
        }
    }

    return true;
}

} // namespace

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

bool is_excluded(lxb_dom_node_t *node, bool whole_page) noexcept {
    if (node == nullptr || node->type != LXB_DOM_NODE_TYPE_ELEMENT) {
        return false;
    }
    // 布尔属性 hidden:出现即生效,不解析值
    if (element_attribute(node, "hidden").data() != nullptr) {
        return true;
    }
    if (tag_is(node, LXB_TAG_SCRIPT) || tag_is(node, LXB_TAG_STYLE)
        || tag_is(node, LXB_TAG_TEMPLATE) || tag_is(node, LXB_TAG_NOSCRIPT)
        || tag_is(node, LXB_TAG_HEAD) || tag_is(node, LXB_TAG_TITLE) || tag_is(node, LXB_TAG_IFRAME)
        || tag_is(node, LXB_TAG_OBJECT) || tag_is(node, LXB_TAG_EMBED)) {
        return true;
    }
    if (!whole_page) {
        return false;
    }
    // 整页模式额外排除导航/侧栏/页脚/表单及名单 class
    if (tag_is(node, LXB_TAG_NAV) || tag_is(node, LXB_TAG_ASIDE) || tag_is(node, LXB_TAG_FOOTER)
        || tag_is(node, LXB_TAG_FORM)) {
        return true;
    }
    return has_excluded_class(node);
}

std::string extract_text(lxb_dom_node_t *subtree, std::uint64_t max_output_bytes) noexcept {
    if (subtree == nullptr || max_output_bytes == 0) {
        return {};
    }
    std::string out;

    // 显式栈做深度优先;Frame 记录“退出某元素时是否需换行”
    struct Frame {
        lxb_dom_node_t *node;
        bool add_newline;
    };

    std::vector<Frame> stack{{subtree, false}};
    while (!stack.empty()) {
        Frame frame = stack.back();
        stack.pop_back();
        lxb_dom_node_t *node = frame.node;
        if (is_excluded(node, true)) {
            continue; // 整个排除元素连同子树一起跳过
        }
        if (node->type == LXB_DOM_NODE_TYPE_TEXT) {
            const auto &data = lxb_dom_interface_character_data(node)->data;
            out.append(reinterpret_cast<const char *>(data.data), data.length);
            if (out.size() > max_output_bytes) {
                return {};
            }
            continue;
        }
        if (node->type != LXB_DOM_NODE_TYPE_ELEMENT) {
            continue; // 注释等其它节点忽略
        }
        // 子节点反序压栈,保证按文档顺序访问
        std::vector<lxb_dom_node_t *> children;
        for (lxb_dom_node_t *child = node->first_child; child != nullptr; child = child->next) {
            children.push_back(child);
        }
        if (is_block_tag(node)) {
            if (!out.empty() && out.back() != '\n') {
                out.push_back('\n'); // 块级元素开始前换行
            }
        }
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            stack.push_back({*it, false});
        }
    }
    // 折叠连续空白,去首尾
    std::string result;
    result.reserve(out.size());
    bool pending_space = false;
    for (char c : out) {
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            pending_space = !result.empty();
        } else {
            if (pending_space) {
                result.push_back(' ');
            }
            pending_space = false;
            result.push_back(c);
        }
    }
    return result;
}

std::string extract_title(lxb_dom_node_t *region, lxb_dom_node_t *root) noexcept {
    // 1. 优先提取正文区内第一个<h1>
    if (region != nullptr) {
        auto h1s = collect(
            region,
            [](lxb_dom_node_t *n) {
                return tag_is(n, LXB_TAG_H1);
            },
            1);
        if (!h1s.empty()) {
            // 取 <h1> 子树文字,去掉 Sphinx 锚点等干扰元素
            std::string text = extract_text(h1s.front(), 4096);
            if (!text.empty()) {
                return text;
            }
        }
    }

    // 2. 回退:取 <title> 标签的直接文本子节点
    if (root != nullptr) {
        auto titles = collect(
            root,
            [](lxb_dom_node_t *n) {
                return tag_is(n, LXB_TAG_TITLE);
            },
            1);
        if (!titles.empty()) {
            std::string text;
            for (lxb_dom_node_t *child = titles.front()->first_child; child != nullptr;
                child = child->next) {
                if (child->type == LXB_DOM_NODE_TYPE_TEXT) {
                    const auto &data = lxb_dom_interface_character_data(child)->data;
                    text.append(reinterpret_cast<const char *>(data.data), data.length);
                }
            }
            // 折叠空白
            std::string result;
            bool pending = false;
            for (char c : text) {
                if (std::isspace(static_cast<unsigned char>(c)) != 0) {
                    pending = !result.empty();
                } else {
                    if (pending)
                        result.push_back(' ');
                    pending = false;
                    result.push_back(c);
                }
            }
            if (!result.empty())
                return result;
        }
    }

    return {};
}

std::string extract_url(lxb_dom_node_t *root) {
    if (root == nullptr) {
        return {};
    }

    // 1. 优先查找有效的canonical链接
    const auto links = collect(
        root,
        [](lxb_dom_node_t *node) {
            if (!tag_is(node, LXB_TAG_LINK) || element_attribute(node, "rel") != "canonical") {
                return false;
            }

            const std::string href = trim_attribute(element_attribute(node, "href"));
            return is_http_url(href);
        },
        1);

    if (!links.empty()) {
        return trim_attribute(element_attribute(links.front(), "href"));
    }

    // 2. 没有canonical时回退到有效的og:url
    const auto metas = collect(
        root,
        [](lxb_dom_node_t *node) {
            if (!tag_is(node, LXB_TAG_META) || element_attribute(node, "property") != "og:url") {
                return false;
            }

            const std::string content = trim_attribute(element_attribute(node, "content"));
            return is_http_url(content);
        },
        1);

    if (!metas.empty()) {
        return trim_attribute(element_attribute(metas.front(), "content"));
    }

    // 3. 页面没有声明可接受的URL
    return {};
}

bool is_redirect_page(lxb_dom_node_t *root) {
    if (root == nullptr) {
        return false;
    }

    // 查找第一个http-equiv值为refresh的meta元素
    const auto refresh = collect(
        root,
        [](lxb_dom_node_t *node) {
            if (!tag_is(node, LXB_TAG_META)) {
                return false;
            }

            const std::string value = trim_attribute(element_attribute(node, "http-equiv"));
            return ascii_iequals(value, "refresh");
        },
        0);

    return !refresh.empty();
}

} // namespace finch::document
