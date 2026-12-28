/*
 * PROJECT : FINCH
 * FILE    : test_http_request.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关HTTP请求解析测试
 */

#include "../support/check.hpp"

#include <string>

#include <finch/gateway/http_request.hpp>

using namespace finch::gateway;

namespace {

std::string get(const std::string &target, const std::string &headers = "") {
    return "GET " + target + " HTTP/1.1\r\nHost: x\r\n" + headers + "\r\n";
}

// 解析失败时返回 context，成功返回空串
std::string reject(const std::string &head) {
    auto result = parse_http_request(head);
    return result ? std::string() : result.error().context;
}

} // namespace

int main() {
    // 1. 正常请求：路径、%XX、中文、+ 变空格、无值参数、X-Request-Id
    {
        auto result = parse_http_request(
            get("/api/search?q=%E4%B8%AD%E6%96%87+a%26b&limit=5&flag", "X-Request-Id: abc-1.2\r\n"));
        CHECK(result);
        const auto &request = result.value();
        CHECK(request.path == "/api/search");
        CHECK(request.request_id == "abc-1.2");
        CHECK(request.query.size() == 3);
        CHECK(request.query[0].first == "q" && request.query[0].second == "中文 a&b");
        CHECK(request.query[1].first == "limit" && request.query[1].second == "5");
        CHECK(request.query[2].first == "flag" && request.query[2].second.empty());
        CHECK(parse_http_request("GET /healthz HTTP/1.0\r\n\r\n"));
    }

    // 2. X-Request-Id 非法或过长：丢弃但请求仍有效
    {
        auto bad = parse_http_request(get("/a", "X-Request-Id: a b\r\n"));
        CHECK(bad && bad.value().request_id.empty());
        auto longer = parse_http_request(get("/a", "x-request-id: " + std::string(65, 'a') + "\r\n"));
        CHECK(longer && longer.value().request_id.empty());
    }

    // 3. scan_head：不完整、完整、边界
    {
        std::size_t bytes = 99;
        CHECK(scan_head("GET / HTTP/1.1\r\nHost", bytes) == HeadScan::incomplete && bytes == 0);
        const std::string full = get("/a");
        CHECK(scan_head(full + "extra", bytes) == HeadScan::complete && bytes == full.size());
        std::string exact = "GET /a HTTP/1.1\r\nX: ";
        exact += std::string(max_head_bytes - exact.size() - 4, 'a') + "\r\n\r\n";
        CHECK(exact.size() == max_head_bytes);
        CHECK(scan_head(exact, bytes) == HeadScan::complete);
        CHECK(parse_http_request(exact));
        CHECK(scan_head(exact.substr(0, exact.size() - 4) + "a\r\n\r\n", bytes) == HeadScan::too_large);
        CHECK(scan_head(std::string(max_head_bytes, 'a'), bytes) == HeadScan::too_large);
    }

    // 4. 拒绝类与状态码
    CHECK(reject("POST /a HTTP/1.1\r\n\r\n") == "http.method");
    CHECK(reject("GET /a HTTP/2.0\r\n\r\n") == "http.version");
    CHECK(reject("GET /a HTTP/x\r\n\r\n") == "http.syntax");
    CHECK(reject("GET http://h/a HTTP/1.1\r\n\r\n") == "http.syntax");
    CHECK(reject("GET /a#f HTTP/1.1\r\n\r\n") == "http.syntax");
    CHECK(reject("GET  /a HTTP/1.1\r\n\r\n") == "http.syntax");
    CHECK(reject(get("/a", "Content-Length: 5\r\n")) == "http.body");
    CHECK(parse_http_request(get("/a", "Content-Length: 0\r\n")));
    CHECK(reject(get("/a", "Transfer-Encoding: chunked\r\n")) == "http.body");
    CHECK(reject(get("/a", "Expect: 100-continue\r\n")) == "http.body");
    CHECK(reject(get("/a", " folded\r\n")) == "http.syntax");
    CHECK(reject(get("/a", "NoColon\r\n")) == "http.syntax");
    CHECK(reject("GET /a HTTP/1.1\nHost: x\r\n\r\n") == "http.syntax");
    CHECK(reject("GET /a HTTP/1.1\rHost: x\r\n\r\n") == "http.syntax");
    CHECK(reject(get("/a", "X: a\nb\r\n")) == "http.syntax"); // 头部值内的裸LF
    CHECK(reject(get("/a", "X: a\rb\r\n")) == "http.syntax"); // 头部值内的裸CR
    CHECK(reject(std::string("GET /a HTTP/1.1\r\nX: a\0b\r\n\r\n", 30)) == "http.syntax");
    CHECK(reject("GET /a HTTP/1.1\r\n\r\nGET /b HTTP/1.1\r\n\r\n") == "http.syntax");
    CHECK(reject("GET /a HTTP/1.1\r\nHost: x\r\n") == "http.syntax");
    CHECK(reject_status("http.method") == 405);
    CHECK(reject_status("http.version") == 505);
    CHECK(reject_status("http.too_large") == 431);
    CHECK(reject_status("http.syntax") == 400);
    CHECK(reject_status("http.body") == 400);
    CHECK(reject_status("http.query") == 400);

    // 5. 查询串拒绝：非法转义、非法UTF-8、控制字符、重复、过多、过长、空键
    CHECK(reject(get("/a?q=%zz")) == "http.query");
    CHECK(reject(get("/a?q=%4")) == "http.query");
    CHECK(reject(get("/a?q=%")) == "http.query");
    CHECK(reject(get("/a?q=%FF%FE")) == "http.query");
    CHECK(reject(get("/a?q=%00")) == "http.query");
    CHECK(reject(get("/a?q=%0A")) == "http.query");
    CHECK(reject(get("/a?q=1&q=2")) == "http.query");
    CHECK(reject(get("/a?=1")) == "http.query");
    {
        std::string many = "/a?";
        for (std::size_t i = 0; i <= max_query_params; ++i) many += "k" + std::to_string(i) + "=1&";
        CHECK(reject(get(many)) == "http.query");
        CHECK(reject(get("/a?q=" + std::string(max_query_item_bytes + 1, 'a'))) == "http.query");
        CHECK(parse_http_request(get("/a?q=" + std::string(max_query_item_bytes, 'a'))));
    }
    // 头部行数上限
    {
        std::string headers;
        for (std::size_t i = 0; i <= max_header_count; ++i) headers += "H" + std::to_string(i) + ": 1\r\n";
        CHECK(reject("GET /a HTTP/1.1\r\n" + headers + "\r\n") == "http.too_large");
    }
    return 0;
}
