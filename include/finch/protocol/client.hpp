/*
 * PROJECT : FINCH
 * FILE    : client.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 协议客户端单次交换
 */

#ifndef CLIENT_HPP
#define CLIENT_HPP

#include <cstddef>
#include <cstdint>
#include <string>

#include <finch/base/result.hpp>
#include <finch/protocol/frame_decoder.hpp>

namespace finch::protocol {

/**
 * 一次交换的拥有配置；只接受数值 IP，不解析 DNS，不修改全局信号。
 */
struct ClientConfig final {
    std::string host = "127.0.0.1"; // 数字 IPv4 或 IPv6，不含端口/方括号/zone
    std::uint16_t port = 0;         // 必须非零，端口与 host 分开
    std::uint64_t timeout_ms = 5000; // [1,86400000]，连接/发送/接收共用总期限
    std::size_t max_response_bytes = frame_max_body_bytes; // [2,1048576]，按 Body 字节计
};

/**
 * 新建独占非阻塞连接，发送一帧请求并接收一个已校验的拥有响应帧。
 * 配置或协议失败返回 Error；分配/未知异常传播，RAII 关闭 socket。
 */
[[nodiscard]] base::Result<Frame> exchange(const ClientConfig &config, const Frame &request);

} // namespace finch::protocol

#endif // CLIENT_HPP
