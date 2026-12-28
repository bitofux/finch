/*
 * PROJECT : FINCH
 * FILE    : protocol_connection_config.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 连接核心配置
 */

#ifndef PROTOCOL_CONNECTION_CONFIG_HPP
#define PROTOCOL_CONNECTION_CONFIG_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include <finch/protocol/connection.hpp>

namespace finch::observability {
class Logger;
}

namespace finch::service {
class SearchService;
}

namespace finch::server {

class RoutedRequestSubmitter;

/**
 * 连接核心的固定配置；除指针借用外，其余值在创建时确定。
 */
struct ProtocolConnectionConfig final {
    std::size_t max_connections = 128;                           // 固定连接槽数，范围 [1,65536]
    std::size_t max_body_bytes = protocol::frame_max_body_bytes; // 单帧 Body 上限
    std::size_t read_byte_budget = 65536;                        // 每连接每轮 recv 字节预算
    std::size_t write_byte_budget = 65536;                       // 每连接每轮 send 字节预算
    std::size_t io_attempt_budget = 16;                          // 每连接每轮 I/O 尝试预算
    std::uint32_t reactor_id = 0;                                // 固定 Reactor 身份编号
    RoutedRequestSubmitter *request_submitter = nullptr;         // 可选提交者借用
    protocol::OutputWatermarks output{};                         // 输出水位与硬限，全 0 使用默认值
    observability::Logger *logger = nullptr;                     // 可选日志借用
    std::optional<std::uint64_t> log_index_version;              // 固定日志索引版本
    std::string server_info_body;                                // 无可选动态来源时的固定 SERVER_INFO JSON
    const service::SearchService *service_info = nullptr;        // 可选动态服务信息借用，优先于固定 Body
    std::int64_t idle_timeout_ms = 0;                            // 空闲期限毫秒，0 关闭
    std::int64_t request_timeout_ms = 0;                         // 请求期限毫秒，0 关闭
};

} // namespace finch::server

#endif // PROTOCOL_CONNECTION_CONFIG_HPP
