/*
 * PROJECT : FINCH
 * FILE    : test_deadline_timer.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : timerfd 期限测试
 */

#include "../support/check.hpp"

#include <cerrno>
#include <poll.h>
#include <variant>

#include <finch/io/deadline_timer.hpp>

using finch::io::UniqueFd;
using namespace finch::io;

int main() {
    // 1. 创建 timerfd，初始未设期限
    {
        auto created = create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(created));
        UniqueFd timer{std::move(std::get<UniqueFd>(created))};
        CHECK(timer.get() >= 0);

        const auto drained = drain_deadline_timer(timer.get());
        CHECK(drained.state == TimerDrainState::drained);
        CHECK(drained.successful_reads == 0);
        CHECK(!drained.error);
    }

    // 2. 参数拒绝
    {
        CHECK(arm_deadline_timer(-1, 10).value() == EBADF);
        CHECK(arm_deadline_timer(-1, std::nullopt).value() == EBADF);
        CHECK(arm_deadline_timer(0, 0).value() == EINVAL);
        CHECK(drain_deadline_timer(-1).state == TimerDrainState::failed);
        CHECK(drain_deadline_timer(-1).error.value() == EBADF);
        CHECK(drain_deadline_timer(0, 0).error.value() == EINVAL);
    }

    // 3. 绝对期限到期后可读到期计数，disarm 后不再触发
    {
        auto created = create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(created));
        UniqueFd timer{std::move(std::get<UniqueFd>(created))};
        const auto now = monotonic_now();
        CHECK(now > 0);
        CHECK(!arm_deadline_timer(timer.get(), now + 10 * 1000000));

        pollfd descriptor{timer.get(), POLLIN, 0};
        CHECK(::poll(&descriptor, 1, 1000) == 1);
        CHECK((descriptor.revents & POLLIN) != 0);

        const auto drained = drain_deadline_timer(timer.get());
        CHECK(drained.state == TimerDrainState::drained);
        CHECK(drained.successful_reads == 1);
        CHECK(!drained.error);

        CHECK(!arm_deadline_timer(timer.get(), std::nullopt));
        descriptor.revents = 0;
        CHECK(::poll(&descriptor, 1, 10) == 0);
        CHECK(drain_deadline_timer(timer.get()).successful_reads == 0);
    }

    std::cout << "ok\n";
    return 0;
}
