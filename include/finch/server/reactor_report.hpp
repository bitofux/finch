/*
 * PROJECT : FINCH
 * FILE    : reactor_report.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : Reactor 运行报告
 */

#ifndef REACTOR_REPORT_HPP
#define REACTOR_REPORT_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <system_error>

#include <finch/observability/server_metrics.hpp>

namespace finch::server {

/**
 * Reactor 生命周期状态；quiescing 只表示正在停止，不表示可以销毁。
 */
enum class ReactorState {
    idle,
    running,
    quiescing,
    stopped,
    draining
};

/**
 * 所属 Reactor 线程按值维护的报告。
 * 只由所属 I/O 线程写入，不授予其他线程访问连接状态的权限。
 */
struct ReactorReport final {
    ReactorState state = ReactorState::idle;          // 当前生命周期状态
    bool stop_requested = false;                      // 是否已请求停止
    std::size_t received = 0;                         // Listener 交付的接入尝试数
    std::size_t admitted = 0;                         // 成功构造并注册的连接数
    std::size_t rejected = 0;                         // 未注册就被拒绝的源数
    std::size_t dropped = 0;                          // 注册后释放的连接数
    std::size_t active = 0;                           // 当前活跃连接数
    std::size_t requests = 0;                         // 完整受信请求数，含 Body 拒绝
    std::size_t responses = 0;                        // 输出排空并 finish 成功的响应数
    std::error_code first_error;                      // 启动或运行首因
    std::error_code cleanup_error;                    // 首个清理错误
    std::error_code first_connection_error;           // 首个连接局部错误
    std::size_t completion_received = 0;              // 已取出的 Completion 数
    std::size_t completion_applied = 0;               // 成功应用到连接的结果数
    std::size_t completion_stale = 0;                 // 身份表拒绝的陈旧结果数
    std::size_t completion_rejected = 0;              // 当前身份但状态不匹配的结果数
    std::size_t completion_discarded = 0;             // 停止后丢弃的残留结果数
    std::size_t output_limit_rejections = 0;          // 输出硬限拒绝次数
    std::size_t output_limit_closes = 0;              // 降级错误也无法入队而关闭的次数
    std::size_t idle_timeouts = 0;                    // 空闲期限到期数
    std::size_t request_timeouts = 0;                 // 请求期限到期数
    observability::ConnectionIo io;                   // 已关闭与活跃连接累计 I/O
    std::uint64_t input_bytes = 0;                    // 活跃连接输入缓冲总可读字节
    std::uint64_t output_bytes = 0;                   // 活跃连接输出缓冲总可读字节
    std::uint64_t protocol_errors = 0;                // 坏头、截帧和坏 Body 次数
    std::array<std::uint64_t, 4> request_types{};     // PING/INFO/SEARCH/SUGGEST 次数
    std::array<std::uint64_t, 7> response_statuses{}; // status 0..6 入队次数
    bool drain_started = false;                       // 是否观察到排空请求
    std::size_t drain_responses = 0;                  // 排空阶段完成的响应数
    std::size_t drain_timeouts = 0;                   // 排空阶段超时关闭数
};

} // namespace finch::server

#endif // REACTOR_REPORT_HPP
