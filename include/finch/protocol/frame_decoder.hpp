/*
 * PROJECT : FINCH
 * FILE    : frame_decoder.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 协议帧头校验与增量拆帧
 */

#ifndef FRAME_DECODER_HPP
#define FRAME_DECODER_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>

#include <finch/io/buffer.hpp>

namespace finch::protocol {

// 版本1固定帧头字节数，不依赖C++对象布局
inline constexpr std::size_t frame_header_bytes = 24;
// 版本1 Body硬上限，按序列化后的字节计量
inline constexpr std::size_t frame_max_body_bytes = 1048576;

/**
 * 版本1唯一消息编号；未知值不能按高位推导为合法消息。
 */
enum class MessageType : std::uint16_t {
    ping = 0x0001,                 // 客户端心跳请求
    server_info_request = 0x0002,  // 客户端服务信息请求
    search_request = 0x0003,       // 客户端搜索请求
    suggest_request = 0x0004,      // 客户端推荐请求
    pong = 0x8001,                 // 服务端心跳响应
    server_info_response = 0x8002, // 服务端服务信息响应
    search_response = 0x8003,      // 服务端搜索响应
    suggest_response = 0x8004,     // 服务端推荐响应
    error_response = 0xffff        // 服务端错误响应，status为1-6
};

/**
 * 接收端角色：server只接受请求，client只接受响应。
 */
enum class ReceiveRole {
    server, // 服务端接收，仅请求方向合法
    client  // 客户端接收，仅响应方向合法
};

/**
 * 头部已验证且字节完整的拥有型帧；不代表JSON或业务验证成功。
 */
struct Frame final {
    MessageType message_type; // 已验证的线编号
    std::uint16_t status;     // 线上状态：普通消息为0，error_response为1-6
    std::uint64_t request_id; // 非零，连接内的请求关联号
    std::string body;         // 独占的原始Body字节，本层不检查UTF-8与JSON
};

/**
 * 消息编号所属方向；未定义编号为unknown。
 */
enum class MessageDirection {
    unknown, // 未定义编号
    request, // 客户端到服务端
    response // 服务端到客户端
};

// 逐个显式分类已定义编号
[[nodiscard]] MessageDirection message_direction(MessageType type) noexcept;

// error_response的status须为1-6，其余类型须为0
[[nodiscard]] bool status_valid(MessageType type, std::uint16_t status) noexcept;

// 请求类型对应的成功响应类型；响应类型与未知编号返回空
[[nodiscard]] std::optional<MessageType> response_type_for(MessageType request) noexcept;

/**
 * 帧头非法或存储无法容纳的本地拒绝原因，不是线上status。
 */
enum class DecodeError {
    magic,        // magic不为FINC
    version,      // version不为1
    header_size,  // header_size不为24
    message_type, // 未知消息编号
    flags,        // flags非零
    status,       // 类型与status组合非法
    body_length,  // 长度不在[2, 本地Body上限]
    request_id,   // request_id为零
    direction,    // 消息方向与接收角色不符
    buffer_limit  // 帧总长超过该Buffer上限，永远等不到
};

// 三分支结果：monostate需要更多字节，Frame取到一帧，DecodeError拒绝
using DecodeResult = std::variant<std::monostate, Frame, DecodeError>;

/**
 * 按固定顺序验证首帧头；完整时恰好消费一帧并返回拥有型Body。
 * monostate与DecodeError均不改变Buffer；max_body_bytes须在[2,1048576]，
 * role须合法，否则抛std::invalid_argument。
 */
[[nodiscard]] DecodeResult decode_next(
    finch::io::Buffer &input, ReceiveRole role, std::size_t max_body_bytes = frame_max_body_bytes);

} // namespace finch::protocol

#endif // FRAME_DECODER_HPP
