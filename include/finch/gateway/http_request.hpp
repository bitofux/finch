/*
 * PROJECT : FINCH
 * FILE    : http_request.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关的严格HTTP/1.x请求解析（纯函数，不做I/O）
 */

#ifndef HTTP_REQUEST_HPP
#define HTTP_REQUEST_HPP

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <finch/base/result.hpp>

namespace finch::gateway {

// 请求行加全部头部（含结尾空行）的字节上限
inline constexpr std::size_t max_head_bytes = 8192;
// 头部行数上限（不含请求行）
inline constexpr std::size_t max_header_count = 64;
// 查询参数个数上限
inline constexpr std::size_t max_query_params = 16;
// 单个查询键或值解码后的字节上限
inline constexpr std::size_t max_query_item_bytes = 1024;
// X-Request-Id 的字节上限
inline constexpr std::size_t max_request_id_bytes = 64;

/**
 * 请求头扫描结果。
 */
enum class HeadScan {
    incomplete, // 还没读到 \r\n\r\n，且仍有余量，继续读
    complete,   // 已有完整请求头
    too_large   // 超过 max_head_bytes 仍无结束标记，或结束标记之后头部已超限
};

/**
 * 增量判断缓冲区是否已含完整请求头。
 * complete 时 head_bytes 为请求头字节数（含结尾 \r\n\r\n），其余情况置 0。
 */
[[nodiscard]] HeadScan scan_head(std::string_view buffer, std::size_t &head_bytes) noexcept;

/**
 * 解析成功后的请求。
 */
struct HttpRequest final {
    std::string path; // 原始路径，不含查询串，不做解码，例如"/api/search"
    // 已 URL 解码且为合法UTF-8的查询参数，保持出现顺序，键不重复
    std::vector<std::pair<std::string, std::string>> query;
    std::string request_id; // X-Request-Id 的值；缺失或非法时为空，由网关补
};

/**
 * 解析 scan_head 判定为 complete 的请求头（输入恰为请求头字节，含结尾空行）。
 * 失败的 context 为稳定标识：http.syntax / http.method / http.version /
 * http.body / http.too_large / http.query。
 */
[[nodiscard]] base::Result<HttpRequest> parse_http_request(std::string_view head);

/**
 * 失败 context 对应应回给客户端的 HTTP 状态码：
 * syntax/body/query 为400，method 为405，version 为505，too_large 为431，未知 context 为400。
 */
[[nodiscard]] int reject_status(std::string_view context) noexcept;

} // namespace finch::gateway

#endif // HTTP_REQUEST_HPP
