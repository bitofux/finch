/*
 * PROJECT : FINCH
 * FILE    : eventfd_wakeup.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 有限eventfd通知与清空实现 
 */

#include <finch/io/eventfd_wakeup.hpp>

#include <cerrno>
#include <cstdint>
#include <sys/eventfd.h>
#include <unistd.h>

#include "counter_drain.hpp"

namespace finch::io {

FdResult create_eventfd_wakeup() noexcept {
    const int fd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (fd < 0) {
        return base::errno_code(errno);
    }
    return UniqueFd{fd};
}

std::error_code notify_eventfd(int stable_fd) noexcept {
    if (stable_fd < 0) {
        return base::errno_code(EBADF);
    }
    const std::uint64_t one = 1;
    for (std::size_t attempt = 0; attempt < eventfd_attempt_limit; ++attempt) {
        const auto bytes = ::write(stable_fd, &one, sizeof(one));
        if (bytes == static_cast<ssize_t>(sizeof(one))) {
            return {};
        }
        if (bytes >= 0) {
            return base::errno_code(EIO);
        }
        const int error = errno;
        if (error == EINTR) {
            continue;
        }
        // eventfd饱和时已可读；不等待容量，也不把已提交结果收回
        if (error == EAGAIN) {
            return {};
        }
        return base::errno_code(error);
    }
    return base::errno_code(EINTR);
}

EventFdDrainResult drain_eventfd(int stable_fd, std::size_t max_attempts) noexcept {
    return drain_counter_fd<EventFdDrainResult, EventFdDrainState>(stable_fd, max_attempts);
}

} // namespace finch::io
