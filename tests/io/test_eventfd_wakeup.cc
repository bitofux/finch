/*
 * PROJECT : FINCH
 * FILE    : test_eventfd_wakeup.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <cstdint>
#include <fcntl.h>
#include <limits>
#include <sys/epoll.h>
#include <unistd.h>
#include <variant>

#include <finch/io/epoll_ops.hpp>
#include <finch/io/eventfd_wakeup.hpp>

using namespace finch::io;

int main() {
    auto created = create_eventfd_wakeup();
    CHECK(std::holds_alternative<UniqueFd>(created));
    auto fd = std::move(std::get<UniqueFd>(created));
    CHECK((::fcntl(fd.get(), F_GETFL) & O_NONBLOCK) != 0);
    CHECK((::fcntl(fd.get(), F_GETFD) & FD_CLOEXEC) != 0);

    // 1. 空eventfd的drain是正常观测
    const auto empty = drain_eventfd(fd.get());
    CHECK(empty.state == EventFdDrainState::drained && empty.successful_reads == 0 && !empty.error);

    // 2. 普通eventfd聚合计数，不是信号量
    for (int i = 0; i < 5; ++i) {
        CHECK(!notify_eventfd(fd.get()));
    }
    std::uint64_t counter = 0;
    CHECK(::read(fd.get(), &counter, sizeof(counter)) == static_cast<ssize_t>(sizeof(counter)));
    CHECK(counter == 5);

    // 3. 预算限制：成功读到一次不等于已经清空
    CHECK(!notify_eventfd(fd.get()));
    const auto limited = drain_eventfd(fd.get(), 1);
    CHECK(limited.state == EventFdDrainState::budget_exhausted && limited.successful_reads == 1);
    CHECK(drain_eventfd(fd.get()).state == EventFdDrainState::drained);

    // 4. 参数错误
    CHECK(drain_eventfd(fd.get(), 0).error.value() == EINVAL);
    CHECK(notify_eventfd(-1).value() == EBADF);
    CHECK(drain_eventfd(-1, 0).error.value() == EBADF);

    // 5. 计数饱和后EAGAIN仍按成功处理，因为fd已经可读
    const auto saturated = std::numeric_limits<std::uint64_t>::max() - 1;
    CHECK(::write(fd.get(), &saturated, sizeof(saturated))
          == static_cast<ssize_t>(sizeof(saturated)));
    for (int i = 0; i < 3; ++i) {
        CHECK(!notify_eventfd(fd.get()));
    }
    const auto drained = drain_eventfd(fd.get());
    CHECK(drained.state == EventFdDrainState::drained && drained.successful_reads == 1);

    // 6. eventfd与epoll联动：通知触发可读，清空后不再可读
    auto epoll_result = create_epoll();
    auto epoll = std::move(std::get<UniqueFd>(epoll_result));
    constexpr std::uint64_t token = 0xabcdef0123456789ULL;
    CHECK(!epoll_add(epoll.get(), fd.get(), EPOLLIN, token));
    epoll_event event{};
    CHECK(::epoll_wait(epoll.get(), &event, 1, 0) == 0);
    CHECK(!notify_eventfd(fd.get()));
    CHECK(::epoll_wait(epoll.get(), &event, 1, 0) == 1 && event.data.u64 == token);
    CHECK(drain_eventfd(fd.get()).state == EventFdDrainState::drained);
    CHECK(::epoll_wait(epoll.get(), &event, 1, 0) == 0);
    CHECK(!epoll_remove(epoll.get(), fd.get()));

    std::cout << "ok\n";
    return 0;
}
