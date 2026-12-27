/*
 * PROJECT : FINCH
 * FILE    : counter_drain.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : eventfd/timerfd 有限计数读取辅助
 */

#ifndef FINCH_IO_COUNTER_DRAIN_HPP
#define FINCH_IO_COUNTER_DRAIN_HPP

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <unistd.h>

#include <finch/base/sys_result.hpp>

namespace finch::io {

// eventfd 与 timerfd 共用：有限次读取 8 字节计数，EINTR 与成功读取均占一次尝试
template <typename Result, typename State>
Result drain_counter_fd(int stable_fd, std::size_t max_attempts) noexcept {
    if (stable_fd < 0) {
        return {State::failed, 0, base::errno_code(EBADF)};
    }
    if (max_attempts == 0) {
        return {State::failed, 0, base::errno_code(EINVAL)};
    }
    std::size_t reads = 0;
    for (std::size_t attempt = 0; attempt < max_attempts; ++attempt) {
        std::uint64_t ignored = 0;
        const auto bytes = ::read(stable_fd, &ignored, sizeof(ignored));
        if (bytes == static_cast<ssize_t>(sizeof(ignored))) {
            ++reads;
            continue;
        }
        if (bytes >= 0) {
            return {State::failed, reads, base::errno_code(EIO)};
        }
        const int error = errno;
        if (error == EINTR) {
            continue;
        }
        if (error == EAGAIN || error == EWOULDBLOCK) {
            return {State::drained, reads, {}};
        }
        return {State::failed, reads, base::errno_code(error)};
    }
    // 预算耗尽只表示本次停止读取，不表示计数已经清空
    return {State::budget_exhausted, reads, {}};
}

} // namespace finch::io

#endif // FINCH_IO_COUNTER_DRAIN_HPP
