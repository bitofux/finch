/*
 * PROJECT : FINCH
 * FILE    : test_signalfd_source.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 终止信号 signalfd 原语测试
 */

#include "../support/check.hpp"

#include <cerrno>
#include <csignal>
#include <pthread.h>
#include <utility>
#include <variant>

#include <finch/io/signalfd_source.hpp>

using namespace finch::io;

int main() {
    sigset_t original;
    CHECK(::pthread_sigmask(SIG_BLOCK, nullptr, &original) == 0);

    // 1. 未屏蔽终止信号时预检拒绝创建
    sigset_t unblocked = original;
    CHECK(::sigdelset(&unblocked, SIGINT) == 0);
    CHECK(::sigdelset(&unblocked, SIGTERM) == 0);
    CHECK(::pthread_sigmask(SIG_SETMASK, &unblocked, nullptr) == 0);
    const auto rejected = create_termination_signalfd();
    CHECK(std::holds_alternative<std::error_code>(rejected));
    CHECK(std::get<std::error_code>(rejected).value() == EINVAL);

    // 2. 屏蔽幂等，创建后可读取且空闲时返回 drained
    CHECK(!block_termination_signals());
    CHECK(!block_termination_signals());
    sigset_t current;
    CHECK(::pthread_sigmask(SIG_BLOCK, nullptr, &current) == 0);
    CHECK(::sigismember(&current, SIGINT) == 1);
    CHECK(::sigismember(&current, SIGTERM) == 1);

    auto created = create_termination_signalfd();
    CHECK(std::holds_alternative<UniqueFd>(created));
    UniqueFd fd{std::move(std::get<UniqueFd>(created))};
    const auto empty = drain_termination_signalfd(fd.get());
    CHECK(empty.state == SignalFdDrainState::drained);
    CHECK(empty.signal_number == 0 && empty.records == 0);
    CHECK(drain_termination_signalfd(-1).error.value() == EBADF);
    CHECK(drain_termination_signalfd(fd.get(), 0).error.value() == EINVAL);

    // 3. SIGINT/SIGTERM 分别读取，records 为完整记录数
    CHECK(::kill(::getpid(), SIGINT) == 0);
    const auto interrupted = drain_termination_signalfd(fd.get());
    CHECK(interrupted.state == SignalFdDrainState::drained);
    CHECK(interrupted.signal_number == SIGINT);
    CHECK(interrupted.records == 1);
    CHECK(drain_termination_signalfd(fd.get()).records == 0);

    CHECK(::kill(::getpid(), SIGTERM) == 0);
    const auto terminated = drain_termination_signalfd(fd.get());
    CHECK(terminated.state == SignalFdDrainState::drained);
    CHECK(terminated.signal_number == SIGTERM);
    CHECK(terminated.records == 1);

    // 4. 预算耗尽只返回本轮已读记录，下一次仍可继续读取
    CHECK(::kill(::getpid(), SIGINT) == 0);
    const auto limited = drain_termination_signalfd(fd.get(), 1);
    CHECK(limited.state == SignalFdDrainState::budget_exhausted);
    CHECK(limited.signal_number == SIGINT);
    CHECK(limited.records == 1);
    const auto consumed = drain_termination_signalfd(fd.get());
    CHECK(consumed.state == SignalFdDrainState::drained);
    CHECK(consumed.records == 0);

    // 5. 重载信号：未屏蔽 SIGUSR1 时预检拒绝；开启后只计入 reload_records，不当作停止信号
    {
        sigset_t no_usr1 = original;
        CHECK(::sigdelset(&no_usr1, SIGUSR1) == 0);
        CHECK(::pthread_sigmask(SIG_SETMASK, &no_usr1, nullptr) == 0);
        CHECK(!block_termination_signals());
        const auto refused = create_termination_signalfd(true);
        CHECK(std::holds_alternative<std::error_code>(refused));
        CHECK(std::get<std::error_code>(refused).value() == EINVAL);

        CHECK(!block_termination_signals(true));
        auto reload_created = create_termination_signalfd(true);
        CHECK(std::holds_alternative<UniqueFd>(reload_created));
        UniqueFd reload_fd{std::move(std::get<UniqueFd>(reload_created))};
        CHECK(::kill(::getpid(), SIGUSR1) == 0);
        CHECK(::kill(::getpid(), SIGTERM) == 0);
        const auto mixed = drain_termination_signalfd(reload_fd.get(), 64, true);
        CHECK(mixed.state == SignalFdDrainState::drained);
        CHECK(mixed.reload_records == 1);
        CHECK(mixed.records == 1 && mixed.signal_number == SIGTERM);

        // 默认模式下读到 SIGUSR1 是协议错误
        CHECK(::kill(::getpid(), SIGUSR1) == 0);
        const auto unexpected = drain_termination_signalfd(reload_fd.get());
        CHECK(unexpected.state == SignalFdDrainState::failed);
        CHECK(unexpected.error.value() == EIO);
    }

    CHECK(::pthread_sigmask(SIG_SETMASK, &original, nullptr) == 0);
    std::cout << "ok\n";
    return 0;
}
