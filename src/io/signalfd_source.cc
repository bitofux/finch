/*
 * PROJECT : FINCH
 * FILE    : signalfd_source.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 终止信号 signalfd 来源实现
 */

#include <finch/io/signalfd_source.hpp>

#include <cerrno>
#include <csignal>
#include <pthread.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include <finch/base/sys_result.hpp>

namespace finch::io {

namespace {

sigset_t managed_set(bool include_reload) noexcept {
    sigset_t set;
    ::sigemptyset(&set);
    ::sigaddset(&set, SIGINT);
    ::sigaddset(&set, SIGTERM);
    if (include_reload) {
        ::sigaddset(&set, SIGUSR1);
    }
    return set;
}

} // namespace

std::error_code block_termination_signals(bool include_reload) noexcept {
    const auto set = managed_set(include_reload);
    // pthread 接口直接返回错误码，不读取可能过期的 errno
    return base::errno_code(::pthread_sigmask(SIG_BLOCK, &set, nullptr));
}

FdResult create_termination_signalfd(bool include_reload) noexcept {
    sigset_t current;
    if (const int error = ::pthread_sigmask(SIG_BLOCK, nullptr, &current)) {
        return base::errno_code(error);
    }
    if (::sigismember(&current, SIGINT) != 1 || ::sigismember(&current, SIGTERM) != 1
        || (include_reload && ::sigismember(&current, SIGUSR1) != 1)) {
        return base::errno_code(EINVAL);
    }
    const auto set = managed_set(include_reload);
    const int fd = ::signalfd(-1, &set, SFD_NONBLOCK | SFD_CLOEXEC);
    if (fd < 0) {
        return base::errno_code(errno);
    }
    return UniqueFd{fd};
}

SignalFdDrainResult drain_termination_signalfd(
    int stable_fd, std::size_t max_attempts, bool include_reload) noexcept {
    SignalFdDrainResult result{SignalFdDrainState::failed, 0, 0, 0, {}};
    if (stable_fd < 0) {
        result.error = base::errno_code(EBADF);
        return result;
    }
    if (max_attempts == 0) {
        result.error = base::errno_code(EINVAL);
        return result;
    }
    for (std::size_t attempt = 0; attempt < max_attempts; ++attempt) {
        signalfd_siginfo record{};
        const auto bytes = ::read(stable_fd, &record, sizeof(record));
        if (bytes == static_cast<ssize_t>(sizeof(record))) {
            if (include_reload && record.ssi_signo == SIGUSR1) {
                ++result.reload_records;
                continue;
            }
            if (record.ssi_signo != SIGINT && record.ssi_signo != SIGTERM) {
                result.error = base::errno_code(EIO);
                return result;
            }
            if (result.signal_number == 0) {
                result.signal_number = static_cast<int>(record.ssi_signo);
            }
            ++result.records;
            continue;
        }
        if (bytes >= 0) {
            // 短读或 EOF 都不构成完整信号记录
            result.error = base::errno_code(EIO);
            return result;
        }
        const int error = errno;
        if (error == EINTR) {
            continue;
        }
        if (error == EAGAIN || error == EWOULDBLOCK) {
            result.state = SignalFdDrainState::drained;
            return result;
        }
        result.error = base::errno_code(error);
        return result;
    }
    // 预算耗尽只表示本轮停止读取，signalfd 仍可保持可读
    result.state = SignalFdDrainState::budget_exhausted;
    return result;
}

} // namespace finch::io
