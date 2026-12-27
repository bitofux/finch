/*
 * PROJECT : FINCH
 * FILE    : deadline_timer.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 单调时钟期限 timerfd 实现
 */

#include <finch/io/deadline_timer.hpp>

#include <cerrno>
#include <ctime>
#include <limits>
#include <sys/timerfd.h>
#include <unistd.h>

#include "counter_drain.hpp"

namespace finch::io {

namespace {

constexpr DeadlineTime billion = 1000000000;

} // namespace

DeadlineTime monotonic_now() noexcept {
    timespec value{};
    ::clock_gettime(CLOCK_MONOTONIC, &value);
    return static_cast<DeadlineTime>(value.tv_sec) * billion + value.tv_nsec;
}

base::SysResult<UniqueFd> create_deadline_timer() noexcept {
    const int fd = ::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (fd < 0) {
        return base::errno_code(errno);
    }
    return UniqueFd{fd};
}

std::error_code arm_deadline_timer(
    int stable_fd, std::optional<DeadlineTime> when) noexcept {
    if (stable_fd < 0) {
        return base::errno_code(EBADF);
    }
    if (when && *when <= 0) {
        return base::errno_code(EINVAL);
    }
    itimerspec setting{};
    if (when) {
        // Linux time_t 足以容纳 int64 纳秒的整秒部分
        static_assert(std::numeric_limits<time_t>::max()
                      >= std::numeric_limits<DeadlineTime>::max() / billion);
        setting.it_value.tv_sec = static_cast<time_t>(*when / billion);
        setting.it_value.tv_nsec = static_cast<long>(*when % billion);
    }
    if (::timerfd_settime(stable_fd, TFD_TIMER_ABSTIME, &setting, nullptr) < 0) {
        return base::errno_code(errno);
    }
    return {};
}

TimerDrainResult drain_deadline_timer(int stable_fd, std::size_t max_attempts) noexcept {
    return drain_counter_fd<TimerDrainResult, TimerDrainState>(stable_fd, max_attempts);
}

} // namespace finch::io
