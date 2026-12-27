/*
 * PROJECT : FINCH
 * FILE    : deadline_timer.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 单调时钟期限 timerfd
 */

#ifndef DEADLINE_TIMER_HPP
#define DEADLINE_TIMER_HPP

#include <cstddef>
#include <optional>
#include <system_error>

#include <finch/base/sys_result.hpp>
#include <finch/io/deadline_queue.hpp>
#include <finch/io/unique_fd.hpp>

namespace finch::io {

// 每次 timerfd 清空最多尝试 64 次 read
inline constexpr std::size_t deadline_timer_attempt_limit = 64;

// CLOCK_MONOTONIC 当前纳秒；有效时钟下不会失败
[[nodiscard]] DeadlineTime monotonic_now() noexcept;

// 创建 CLOCK_MONOTONIC、TFD_NONBLOCK|TFD_CLOEXEC、初始 disarmed 的 timerfd
[[nodiscard]] base::SysResult<UniqueFd> create_deadline_timer() noexcept;

// 以 TFD_TIMER_ABSTIME 设置一次绝对期限；空值表示 disarm
[[nodiscard]] std::error_code arm_deadline_timer(
    int stable_fd, std::optional<DeadlineTime> when) noexcept;

/**
 * timerfd 清空停止原因。
 */
enum class TimerDrainState {
    drained,          // 读到 EAGAIN，当前没有到期通知
    budget_exhausted, // 成功读取或 EINTR 次数达到预算
    failed            // 参数或系统错误
};

/**
 * 有限清空 timerfd 的统计；读取次数不等同于到期期限数。
 */
struct TimerDrainResult final {
    TimerDrainState state; // 本次停止原因
    std::size_t successful_reads; // 成功 read 次数，不是到期条目数
    std::error_code error; // 仅 failed 非空
};

// 有限读取普通单次 timerfd，EINTR 与成功 read 均占一次尝试
[[nodiscard]] TimerDrainResult drain_deadline_timer(
    int stable_fd, std::size_t max_attempts = deadline_timer_attempt_limit) noexcept;

} // namespace finch::io

#endif // DEADLINE_TIMER_HPP
