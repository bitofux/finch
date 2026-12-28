/*
 * PROJECT : FINCH
 * FILE    : http_request.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关的严格HTTP/1.x请求解析
 */

#include <finch/gateway/http_request.hpp>

#include <algorithm>
#include <cstdint>
#include <utf8.h>

namespace finch::gateway {

namespace {

constexpr std::string_view head_end = "\r\n\r\n";

base::Result<HttpRequest> fail(const char *context, const char *message) {
    return base::Result<HttpRequest>::failure(base::Error{message, context});
}

char lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equals_ignore_case(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower(x) == lower(y); });
}

// RFC 7230 token 字符
bool is_token_char(char c) noexcept {
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
        return true;
    }
    return std::string_view("!#$%&'*+-.^_`|~").find(c) != std::string_view::npos;
}

bool is_control(char c) noexcept {
    const auto byte = static_cast<unsigned char>(c);
    return byte < 0x20 || byte == 0x7f;
}

std::string_view trim(std::string_view text) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

bool valid_request_id(std::string_view value) noexcept {
    if (value.empty() || value.size() > max_request_id_bytes) {
        return false;
    }
    return std::all_of(value.begin(), value.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
               c == '-' || c == '_' || c == '.';
    });
}

int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// 解码 %XX 与 '+'；非法转义、超长、含控制字符或非法UTF-8返回 false
bool decode_component(std::string_view raw, std::string &out) {
    out.clear();
    for (std::size_t i = 0; i < raw.size(); ++i) {
        char c = raw[i];
        if (c == '%') {
            if (i + 2 >= raw.size()) return false; // %后不足两个字符
            const int hi = hex_value(raw[i + 1]);
            const int lo = hex_value(raw[i + 2]);
            if (hi < 0 || lo < 0) return false;
            c = static_cast<char>((hi << 4) | lo);
            i += 2;
        } else if (c == '+') {
            c = ' ';
        }
        if (is_control(c)) return false;
        out.push_back(c);
        if (out.size() > max_query_item_bytes) return false;
    }
    return utf8::is_valid(out.begin(), out.end());
}

} // namespace

HeadScan scan_head(std::string_view buffer, std::size_t &head_bytes) noexcept {
    head_bytes = 0;
    const auto pos = buffer.find(head_end);
    if (pos == std::string_view::npos) {
        return buffer.size() >= max_head_bytes ? HeadScan::too_large : HeadScan::incomplete;
    }
    if (pos + head_end.size() > max_head_bytes) {
        return HeadScan::too_large;
    }
    head_bytes = pos + head_end.size();
    return HeadScan::complete;
}

base::Result<HttpRequest> parse_http_request(std::string_view head) {
    if (head.size() > max_head_bytes) {
        return fail("http.too_large", "请求头超过上限");
    }
    if (head.size() < head_end.size() || head.substr(head.size() - head_end.size()) != head_end) {
        return fail("http.syntax", "请求头缺少结束标记");
    }
    // 1. 逐字节：控制字符一律拒绝，\r 与 \n 只能成对出现
    for (std::size_t i = 0; i < head.size(); ++i) {
        const char c = head[i];
        if (c == '\r') {
            if (i + 1 >= head.size() || head[i + 1] != '\n') return fail("http.syntax", "裸 CR");
        } else if (c == '\n') {
            if (i == 0 || head[i - 1] != '\r') return fail("http.syntax", "裸 LF");
        } else if (is_control(c) && c != '\t') {
            return fail("http.syntax", "含控制字符");
        }
    }
    // 2. 切行；空行只能是最后一行
    std::vector<std::string_view> lines;
    std::string_view rest = head;
    while (true) {
        const auto eol = rest.find("\r\n");
        const auto line = rest.substr(0, eol);
        rest.remove_prefix(eol + 2);
        if (line.empty()) {
            if (!rest.empty()) return fail("http.syntax", "请求头中出现空行");
            break;
        }
        lines.push_back(line);
    }
    if (lines.empty()) return fail("http.syntax", "缺少请求行");
    if (lines.size() - 1 > max_header_count) return fail("http.too_large", "头部行数过多");

    // 3. 请求行：方法 SP 目标 SP 版本
    const auto request_line = lines.front();
    const auto sp1 = request_line.find(' ');
    const auto sp2 = sp1 == std::string_view::npos ? sp1 : request_line.find(' ', sp1 + 1);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos || sp1 == 0 || sp2 == sp1 + 1 ||
        request_line.find(' ', sp2 + 1) != std::string_view::npos || sp2 + 1 >= request_line.size()) {
        return fail("http.syntax", "请求行格式错误");
    }
    const auto method = request_line.substr(0, sp1);
    const auto target = request_line.substr(sp1 + 1, sp2 - sp1 - 1);
    const auto version = request_line.substr(sp2 + 1);
    if (!std::all_of(method.begin(), method.end(), is_token_char)) {
        return fail("http.syntax", "方法含非法字符");
    }
    if (version != "HTTP/1.1" && version != "HTTP/1.0") {
        const bool shaped = version.size() == 8 && version.substr(0, 5) == "HTTP/" &&
                            version[5] >= '0' && version[5] <= '9' && version[6] == '.' &&
                            version[7] >= '0' && version[7] <= '9';
        return shaped ? fail("http.version", "不支持的 HTTP 版本") : fail("http.syntax", "版本格式错误");
    }
    if (method != "GET") return fail("http.method", "只支持 GET");
    if (target.front() != '/') return fail("http.syntax", "目标必须是 origin-form");
    if (std::any_of(target.begin(), target.end(), [](char c) {
            return static_cast<unsigned char>(c) >= 0x80 || c == '#';
        })) {
        return fail("http.syntax", "目标含非法字节");
    }

    HttpRequest request;
    const auto question = target.find('?');
    request.path = std::string(target.substr(0, question));
    const auto raw_query =
        question == std::string_view::npos ? std::string_view{} : target.substr(question + 1);

    // 4. 头部
    bool id_seen = false;
    for (std::size_t i = 1; i < lines.size(); ++i) {
        const auto line = lines[i];
        if (line.front() == ' ' || line.front() == '\t') return fail("http.syntax", "不支持头部折行");
        const auto colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0) return fail("http.syntax", "头部缺少冒号");
        const auto name = line.substr(0, colon);
        if (!std::all_of(name.begin(), name.end(), is_token_char)) {
            return fail("http.syntax", "头部名含非法字符");
        }
        const auto value = trim(line.substr(colon + 1));
        if (equals_ignore_case(name, "content-length")) {
            if (value.empty() || !std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                return fail("http.syntax", "Content-Length 非法");
            }
            if (value.find_first_not_of('0') != std::string_view::npos) {
                return fail("http.body", "不接受请求体");
            }
        } else if (equals_ignore_case(name, "transfer-encoding") || equals_ignore_case(name, "expect")) {
            return fail("http.body", "不支持 Transfer-Encoding 或 Expect");
        } else if (equals_ignore_case(name, "x-request-id") && !id_seen) {
            id_seen = true;
            if (valid_request_id(value)) request.request_id = std::string(value);
        }
    }

    // 5. 查询串
    std::string_view remaining = raw_query;
    while (!remaining.empty()) {
        const auto amp = remaining.find('&');
        const auto item = remaining.substr(0, amp);
        remaining = amp == std::string_view::npos ? std::string_view{} : remaining.substr(amp + 1);
        if (item.empty()) continue;
        const auto eq = item.find('=');
        std::string key;
        std::string value;
        if (!decode_component(item.substr(0, eq), key) || key.empty() ||
            (eq != std::string_view::npos && !decode_component(item.substr(eq + 1), value))) {
            return fail("http.query", "查询参数非法");
        }
        if (request.query.size() >= max_query_params) return fail("http.query", "查询参数过多");
        for (const auto &existing : request.query) {
            if (existing.first == key) return fail("http.query", "查询参数重复");
        }
        request.query.emplace_back(std::move(key), std::move(value));
    }
    return base::Result<HttpRequest>::success(std::move(request));
}

int reject_status(std::string_view context) noexcept {
    if (context == "http.method") return 405;
    if (context == "http.version") return 505;
    if (context == "http.too_large") return 431;
    return 400;
}

} // namespace finch::gateway
