/*
 * PROJECT : FINCH
 * FILE    : signalfd_source.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 终止信号 signalfd 来源
 */

#ifndef SIGNALFD_SOURCE_HPP
#define SIGNALFD_SOURCE_HPP

#include <cstddef>
#include <system_error>

#include <finch/io/unique_fd.hpp>

namespace finch::io {

// 每次清空最多尝试 64 次 read，EINTR 也占一次尝试
inline constexpr std::size_t signalfd_attempt_limit = 64;

/**
 * signalfd 清空停止原因。
 */
enum class SignalFdDrainState {
    drained,          // 读到 EAGAIN，当前没有终止信号
    budget_exhausted, // 读取或 EINTR 次数达到预算
    failed            // 参数、短读或系统错误
};

/**
 * 本次有限读取的拥有值，不携带 fd 或记录存储借用。
 */
struct SignalFdDrainResult final {
    SignalFdDrainState state = SignalFdDrainState::failed; // 本次停止原因
    int signal_number = 0;                                // 首个 SIGINT/SIGTERM，0 表示尚无
    std::size_t records = 0;                              // 完整终止信号记录数
    std::size_t reload_records = 0;                       // SIGUSR1 记录数，仅 include_reload 时计数，不表示停止
    std::error_code error;                                // 仅 failed 非空
};

// 当前线程以 SIG_BLOCK 加入 SIGINT/SIGTERM（include_reload 时加 SIGUSR1），不改变其他 mask 位或 disposition
[[nodiscard]] std::error_code block_termination_signals(bool include_reload = false) noexcept;

// 预检当前线程已屏蔽所管理信号，创建 NONBLOCK|CLOEXEC signalfd
[[nodiscard]] FdResult create_termination_signalfd(bool include_reload = false) noexcept;

// 有限读取完整 signalfd_siginfo；SIGUSR1 仅在 include_reload 时接受，只计入 reload_records
[[nodiscard]] SignalFdDrainResult drain_termination_signalfd(
    int stable_fd,
    std::size_t max_attempts = signalfd_attempt_limit,
    bool include_reload = false) noexcept;

} // namespace finch::io

#endif // SIGNALFD_SOURCE_HPP
