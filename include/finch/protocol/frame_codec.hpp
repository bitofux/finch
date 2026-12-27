/*
 * PROJECT : FINCH
 * FILE    : frame_codec.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 帧编码、Body准入与统一响应构造
 */

#ifndef FRAME_CODEC_HPP
#define FRAME_CODEC_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include <finch/protocol/frame_decoder.hpp>

namespace finch::protocol {

// 本地JSON容器嵌套上限，根对象计一层
inline constexpr std::size_t frame_max_json_depth = 64;

/**
 * 线上ERROR_RESPONSE的status。
 */
enum class ErrorStatus : std::uint16_t {
    invalid_request = 1,   // 完整合法请求头下的非法Body或业务参数
    overloaded = 2,        // 有界容量拒绝，任务未被接受
    stopping = 3,          // 停止接收新任务
    internal_error = 4,    // 已接受任务内部失败
    deadline_exceeded = 5, // 处理超时，不保证取消任务
    resource_limit = 6     // 业务或输出预算拒绝
};

/**
 * 内存准入或构造错误，不表示连接关闭，也不表示错误响应已发送。
 */
enum class ProtocolError {
    message_type, // Frame中未知类型
    status,       // 类型与status组合非法，或错误helper的status未知
    body_length,  // Body字节数不在[2,max_body_bytes]
    request_id,   // 关联号为零
    direction,    // 类型与接收方角色不符
    utf8,         // Body不是严格UTF-8
    json,         // JSON语法、转义、数值表示失败，或含BOM、原始NUL
    json_object,  // JSON根值不是对象
    json_depth,   // 容器嵌套超过64层
    heartbeat     // PING/PONG的Body不恰为{}
};

// 成功拥有完整线字节，失败只有本地错误，无部分输出
using EncodeResult = std::variant<std::string, ProtocolError>;
// 成功拥有响应Frame，失败只有本地错误
using ResponseResult = std::variant<Frame, ProtocolError>;

/**
 * 检查Frame字段与Body；receiver是接收这些字节的一方（请求用server，响应用client）。
 * 通过返回nullopt；max_body_bytes须在[2,1048576]，receiver须合法，否则抛std::invalid_argument。
 */
[[nodiscard]] std::optional<ProtocolError> validate_frame(
    const Frame &frame, ReceiveRole receiver, std::size_t max_body_bytes = frame_max_body_bytes);

/**
 * 完整验证后写出24字节大端帧头和原样Body；失败不产生任何输出。
 */
[[nodiscard]] EncodeResult encode_frame(
    const Frame &frame, ReceiveRole receiver, std::size_t max_body_bytes = frame_max_body_bytes);

/**
 * 验证完整请求后映射为对应成功响应，status为0，request_id原值回传。
 */
[[nodiscard]] ResponseResult make_response(
    const Frame &request, std::string_view body, std::size_t max_body_bytes = frame_max_body_bytes);

/**
 * 对头部合法的请求构造固定诊断JSON的错误响应；允许请求Body本身非法。
 */
[[nodiscard]] ResponseResult make_error_response(
    const Frame &request, ErrorStatus status, std::size_t max_body_bytes = frame_max_body_bytes);

} // namespace finch::protocol

#endif // FRAME_CODEC_HPP
