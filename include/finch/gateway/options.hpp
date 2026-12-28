/*
 * PROJECT : FINCH
 * FILE    : options.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : finch-gateway 命令行选项
 */

#ifndef GATEWAY_OPTIONS_HPP
#define GATEWAY_OPTIONS_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <finch/base/result.hpp>
#include <finch/gateway/gateway_task.hpp>

namespace finch::gateway {

/**
 * 网关进程配置。
 */
struct GatewayOptions final {
    std::string listen_address = "127.0.0.1"; // 只允许回环地址：127.0.0.0/8 或 ::1
    std::uint16_t port = 0;                   // 监听端口，0 由内核分配
    std::size_t workers = 16;                 // IO 型线程数，1-64
    std::size_t queue_capacity = 64;          // 等待处理的连接上限，1-1024
    std::string log_file;                     // 访问日志文件；空为 stderr
    GatewayConfig config;                     // 后端地址与三个期限
};

/**
 * 解析“名称 值”成对的参数；--backend-port 必填。
 * 未知、重复、缺值、越界、非回环监听地址均失败，context 为 gateway.option。
 */
[[nodiscard]] base::Result<GatewayOptions> parse_gateway_options(
    const std::vector<std::string> &arguments);

} // namespace finch::gateway

#endif // GATEWAY_OPTIONS_HPP
