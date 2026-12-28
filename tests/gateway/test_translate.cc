/*
 * PROJECT : FINCH
 * FILE    : test_translate.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关翻译层测试
 */

#include "../support/check.hpp"

#include <finch/gateway/translate.hpp>
#include <finch/protocol/frame_codec.hpp>

using namespace finch::gateway;
using finch::protocol::MessageType;

namespace {

HttpRequest make(std::string path, std::vector<std::pair<std::string, std::string>> query = {}) {
    HttpRequest request;
    request.path = std::move(path);
    request.query = std::move(query);
    return request;
}

std::string reject(const HttpRequest &request) {
    auto result = translate_request(request);
    return result ? std::string() : result.error().context;
}

} // namespace

int main() {
    // 1. search：必填、可选字段与类型（数字为JSON数字，文本原样含引号与中文）
    {
        auto result = translate_request(make("/api/search",
            {{"q", "中文 \"a\"\\"}, {"mode", "and"}, {"top_k", "5"}, {"summary_window", "80"},
                {"summary_context", "10"}}));
        CHECK(result);
        CHECK(result.value().route == Route::search);
        CHECK(result.value().message_type == MessageType::search_request);
        // 键按字母序；数字是JSON数字，文本的引号与反斜杠被转义，中文原样
        CHECK(result.value().body ==
              "{\"mode\":\"and\",\"query\":\"中文 \\\"a\\\"\\\\\",\"summary_context\":10,"
              "\"summary_window\":80,\"top_k\":5}");
        // 只有 q：不带其他字段，默认值留给后端
        auto minimal = translate_request(make("/api/search", {{"q", "x"}}));
        CHECK(minimal && minimal.value().body == R"({"query":"x"})");
    }

    // 2. suggest 与 info/healthz
    {
        auto suggest = translate_request(
            make("/api/suggest", {{"key", "ab"}, {"top_k", "3"}, {"normalize_key", "false"}}));
        CHECK(suggest && suggest.value().message_type == MessageType::suggest_request);
        CHECK(suggest.value().body == R"({"key":"ab","normalize_key":false,"top_k":3})");
        auto info = translate_request(make("/api/info"));
        CHECK(info && info.value().route == Route::info);
        CHECK(info.value().message_type == MessageType::server_info_request && info.value().body == "{}");
        auto health = translate_request(make("/healthz"));
        CHECK(health && health.value().route == Route::health && health.value().body.empty());
    }

    // 3. 拒绝类：404 与 400，网关不替后端校验范围
    CHECK(reject(make("/")) == "gateway.not_found");
    CHECK(reject(make("/api/search/")) == "gateway.not_found");
    CHECK(reject(make("/api/other")) == "gateway.not_found");
    CHECK(reject(make("/api/search")) == "gateway.param");
    CHECK(reject(make("/api/search", {{"q", "x"}, {"bogus", "1"}})) == "gateway.param");
    CHECK(reject(make("/api/search", {{"q", "x"}, {"top_k", "-1"}})) == "gateway.param");
    CHECK(reject(make("/api/search", {{"q", "x"}, {"top_k", "1x"}})) == "gateway.param");
    CHECK(reject(make("/api/search", {{"q", "x"}, {"top_k", ""}})) == "gateway.param");
    CHECK(reject(make("/api/search", {{"q", "x"}, {"top_k", "1234567890123456789"}})) == "gateway.param");
    CHECK(translate_request(make("/api/search", {{"q", "x"}, {"top_k", "0"}}))); // 范围由后端校验
    CHECK(reject(make("/api/suggest", {{"q", "x"}})) == "gateway.param");
    CHECK(reject(make("/api/suggest", {{"key", "a"}, {"normalize_key", "yes"}})) == "gateway.param");
    CHECK(reject(make("/healthz", {{"a", "b"}})) == "gateway.param");
    CHECK(reject(make("/api/info", {{"a", "b"}})) == "gateway.param");
    CHECK(translate_reject_status("gateway.not_found") == 404);
    CHECK(translate_reject_status("gateway.param") == 400);

    // 4. 后端与客户端错误映射
    CHECK(backend_error_status(1) == 400 && backend_error_status(2) == 503 && backend_error_status(3) == 503);
    CHECK(backend_error_status(4) == 502 && backend_error_status(5) == 504 && backend_error_status(6) == 413);
    CHECK(backend_error_status(99) == 502);
    CHECK(client_error_status("client.timeout") == 504);
    CHECK(client_error_status("client.connect") == 502);
    CHECK(client_error_status("client.eof") == 502);

    // 5. 响应序列化
    {
        HttpResponse ok{200, R"({"a":1})", "rid-1"};
        CHECK(format_response(ok) ==
              "HTTP/1.1 200 OK\r\nContent-Type: application/json; charset=utf-8\r\n"
              "Content-Length: 7\r\nConnection: close\r\nX-Request-Id: rid-1\r\n\r\n{\"a\":1}");
        const auto busy = format_response(HttpResponse{503, error_body(503), ""});
        CHECK(busy.find("HTTP/1.1 503 Service Unavailable\r\n") == 0);
        CHECK(busy.find("Retry-After: 1\r\n") != std::string::npos);
        CHECK(busy.find("X-Request-Id") == std::string::npos);
        CHECK(busy.find(R"({"message":"Service Unavailable"})") != std::string::npos);
        CHECK(format_response(HttpResponse{200, "", ""}).find("Retry-After") == std::string::npos);
        CHECK(error_body(504) == R"({"message":"Gateway Timeout"})");
    }
    return 0;
}
