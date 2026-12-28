/*
 * PROJECT : FINCH
 * FILE    : translate.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关翻译层实现
 */

#include <finch/gateway/translate.hpp>

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <nlohmann/json.hpp>

namespace finch::gateway {

namespace {

using Json = nlohmann::json;

base::Result<TranslatedRequest> fail(const char *context, std::string message) {
    return base::Result<TranslatedRequest>::failure(base::Error{std::move(message), context});
}

// 查询参数里的数字：非空、全为十进制数字、不超过18位（保证放得进 uint64）
bool parse_unsigned(std::string_view text, std::uint64_t &value) noexcept {
    if (text.empty() || text.size() > 18 ||
        !std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        return false;
    }
    value = 0;
    for (const char c : text) {
        value = value * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return true;
}

const std::string *find(const HttpRequest &request, std::string_view name) {
    for (const auto &item : request.query) {
        if (item.first == name) return &item.second;
    }
    return nullptr;
}

// 所有查询键必须在 allowed 中
bool only_allowed(const HttpRequest &request, std::initializer_list<std::string_view> allowed) {
    return std::all_of(request.query.begin(), request.query.end(), [&](const auto &item) {
        return std::find(allowed.begin(), allowed.end(), item.first) != allowed.end();
    });
}

// 把 name 的数字参数写入 json；不存在跳过，格式非法返回 false
bool put_unsigned(const HttpRequest &request, const char *name, Json &json) {
    const auto *text = find(request, name);
    if (text == nullptr) return true;
    std::uint64_t value = 0;
    if (!parse_unsigned(*text, value)) return false;
    json[name] = value;
    return true;
}

const char *reason_phrase(int status) noexcept {
    switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 413: return "Payload Too Large";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        case 504: return "Gateway Timeout";
        case 505: return "HTTP Version Not Supported";
        default: return "Error";
    }
}

} // namespace

base::Result<TranslatedRequest> translate_request(const HttpRequest &request) {
    TranslatedRequest result;
    if (request.path == "/healthz" || request.path == "/api/info") {
        if (!request.query.empty()) return fail("gateway.param", "该路由不接受参数");
        result.route = request.path == "/healthz" ? Route::health : Route::info;
        if (result.route == Route::info) {
            result.message_type = protocol::MessageType::server_info_request;
            result.body = "{}";
        }
        return base::Result<TranslatedRequest>::success(std::move(result));
    }

    Json json = Json::object();
    if (request.path == "/api/search") {
        if (!only_allowed(request, {"q", "mode", "top_k", "summary_window", "summary_context"})) {
            return fail("gateway.param", "未知参数");
        }
        const auto *text = find(request, "q");
        if (text == nullptr) return fail("gateway.param", "缺少参数 q");
        json["query"] = *text;
        if (const auto *mode = find(request, "mode")) json["mode"] = *mode;
        if (!put_unsigned(request, "top_k", json) || !put_unsigned(request, "summary_window", json) ||
            !put_unsigned(request, "summary_context", json)) {
            return fail("gateway.param", "数字参数格式非法");
        }
        result.route = Route::search;
        result.message_type = protocol::MessageType::search_request;
    } else if (request.path == "/api/suggest") {
        if (!only_allowed(request, {"key", "top_k", "normalize_key"})) {
            return fail("gateway.param", "未知参数");
        }
        const auto *text = find(request, "key");
        if (text == nullptr) return fail("gateway.param", "缺少参数 key");
        json["key"] = *text;
        if (!put_unsigned(request, "top_k", json)) return fail("gateway.param", "数字参数格式非法");
        if (const auto *flag = find(request, "normalize_key")) {
            if (*flag != "true" && *flag != "false") return fail("gateway.param", "normalize_key 须为 true 或 false");
            json["normalize_key"] = *flag == "true";
        }
        result.route = Route::suggest;
        result.message_type = protocol::MessageType::suggest_request;
    } else {
        return fail("gateway.not_found", "路径不存在");
    }
    // 非法 UTF-8 已在 H2 拦截；这里 dump 不会抛
    result.body = json.dump();
    return base::Result<TranslatedRequest>::success(std::move(result));
}

int translate_reject_status(std::string_view context) noexcept {
    return context == "gateway.not_found" ? 404 : 400;
}

int backend_error_status(std::uint16_t status) noexcept {
    switch (status) {
        case 1: return 400;
        case 2:
        case 3: return 503;
        case 4: return 502;
        case 5: return 504;
        case 6: return 413;
        default: return 502;
    }
}

int client_error_status(std::string_view context) noexcept {
    return context == "client.timeout" ? 504 : 502;
}

std::string error_body(int status) {
    Json json = Json::object();
    json["message"] = reason_phrase(status);
    return json.dump();
}

std::string format_response(const HttpResponse &response) {
    std::string out = "HTTP/1.1 " + std::to_string(response.status) + " " + reason_phrase(response.status) + "\r\n";
    out += "Content-Type: application/json; charset=utf-8\r\n";
    out += "Content-Length: " + std::to_string(response.body.size()) + "\r\n";
    out += "Connection: close\r\n";
    if (!response.request_id.empty()) out += "X-Request-Id: " + response.request_id + "\r\n";
    if (response.status == 503) out += "Retry-After: 1\r\n";
    out += "\r\n";
    out += response.body;
    return out;
}

} // namespace finch::gateway
