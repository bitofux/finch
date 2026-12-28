/*
 * PROJECT : FINCH
 * FILE    : translate.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关翻译层：HTTP请求→Finch请求，后端结果→HTTP响应（纯函数）
 */

#ifndef GATEWAY_TRANSLATE_HPP
#define GATEWAY_TRANSLATE_HPP

#include <cstdint>
#include <string>
#include <string_view>

#include <finch/base/result.hpp>
#include <finch/gateway/http_request.hpp>
#include <finch/protocol/frame_decoder.hpp>

namespace finch::gateway {

/**
 * 路由结果：决定网关是转发给后端还是本地应答。
 */
enum class Route {
    health, // GET /healthz，网关本地应答，不访问后端
    search, // GET /api/search，转发 SEARCH 请求
    suggest, // GET /api/suggest，转发 SUGGEST 请求
    info    // GET /api/info，转发 SERVER_INFO 请求
};

/**
 * 翻译后的请求。
 */
struct TranslatedRequest final {
    Route route; // 命中的路由
    // 转发时的 Finch 请求类型；health 路由不使用，固定为 ping 仅作占位
    protocol::MessageType message_type = protocol::MessageType::ping;
    std::string body; // 转发时的 JSON Body（由 nlohmann::json 序列化）；health 为空
};

/**
 * 路由并翻译。失败的 context：gateway.not_found（路径未知）、gateway.param（缺必填、
 * 未知参数、数字或布尔格式非法）。数字参数只检查“非负十进制整数且不超过18位”，范围留给后端。
 */
[[nodiscard]] base::Result<TranslatedRequest> translate_request(const HttpRequest &request);

/**
 * 翻译失败 context 对应的 HTTP 状态：gateway.not_found 为404，其余为400。
 */
[[nodiscard]] int translate_reject_status(std::string_view context) noexcept;

/**
 * 后端 error_response 的线上 status（1-6）对应的 HTTP 状态：
 * 1→400，2/3→503，4→502，5→504，6→413，未知→502。
 */
[[nodiscard]] int backend_error_status(std::uint16_t status) noexcept;

/**
 * protocol::exchange 失败 context 对应的 HTTP 状态：client.timeout 为504，其余（含连接失败、
 * 中途断开、响应非法）为502。
 */
[[nodiscard]] int client_error_status(std::string_view context) noexcept;

/**
 * 待序列化的 HTTP 响应。
 */
struct HttpResponse final {
    int status = 200;        // HTTP 状态码
    std::string body;        // JSON Body，原样写出
    std::string request_id;  // 非空时写入 X-Request-Id；调用者保证已通过 H2 校验的字符集
};

/**
 * 网关自己生成的错误 Body：{"message":"<状态短语>"}，不含内部细节。
 */
[[nodiscard]] std::string error_body(int status);

/**
 * 序列化为 HTTP/1.1 响应：状态行、Content-Type（application/json; charset=utf-8）、
 * Content-Length、Connection: close、可选 X-Request-Id；503 附加 Retry-After: 1。
 */
[[nodiscard]] std::string format_response(const HttpResponse &response);

} // namespace finch::gateway

#endif // GATEWAY_TRANSLATE_HPP
