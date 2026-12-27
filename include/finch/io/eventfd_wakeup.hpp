/*
 * PROJECT : FINCH
 * FILE    : eventfd_wakeup.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 有限eventfd通知与清空 
 */

#ifndef EVENTFD_WAKEUP_HPP
#define EVENTFD_WAKEUP_HPP

#include <cstddef>
#include <system_error>

#include <finch/io/unique_fd.hpp>

namespace finch::io {

// 每次通知最多尝试64次write
inline constexpr std::size_t eventfd_attempt_limit = 64;

// 单次eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)，不使用EFD_SEMAPHORE
[[nodiscard]] FdResult create_eventfd_wakeup() noexcept;

// 向稳定借用的非阻塞普通eventfd写入1，有限重试EINTR
[[nodiscard]] std::error_code notify_eventfd(int stable_fd) noexcept;

/**
 * 清空通知的结果状态。
 */
enum class EventFdDrainState {
    drained,          // 读到EAGAIN，当前无通知
    budget_exhausted, // 成功读取和EINTR次数达到预算
    failed            // 参数或系统错误
};

/**
 * 有限批量清空的统计；忽略内核计数值，它不是队列条目数。
 */
struct EventFdDrainResult {
    EventFdDrainState state;      // 本次清空结果
    std::size_t successful_reads; // 成功read次数，不是通知数或工作数
    std::error_code error;        // 仅failed非空
};

// 有限批量清通知；成功read与EINTR均占一次尝试，零预算返回EINVAL
[[nodiscard]] EventFdDrainResult drain_eventfd(
    int stable_fd, std::size_t max_attempts = eventfd_attempt_limit) noexcept;

} // namespace finch::io

#endif // EVENTFD_WAKEUP_HPP
