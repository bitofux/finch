/*
 * PROJECT : FINCH
 * FILE    : test_epoll_ops.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <variant>

#include <finch/io/epoll_ops.hpp>

using namespace finch::io;

int main() {
    // 1. 创建epoll并检查CLOEXEC
    auto created = create_epoll();
    CHECK(std::holds_alternative<UniqueFd>(created));
    auto epoll = std::move(std::get<UniqueFd>(created));
    CHECK(epoll.get() >= 0);
    CHECK((::fcntl(epoll.get(), F_GETFD) & FD_CLOEXEC) != 0);

    // 2. 参数和错误码
    CHECK(epoll_add(-1, 1, EPOLLIN, 0).value() == EBADF);
    CHECK(epoll_add(epoll.get(), -1, EPOLLIN, 0).value() == EBADF);
    int pair[2] = {-1, -1};
    CHECK(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, pair) == 0);
    CHECK(epoll_add(epoll.get(), pair[0], EPOLLET, 0).value() == EINVAL);
    CHECK(epoll_add(epoll.get(), pair[0], EPOLLERR, 0).value() == EINVAL);
    CHECK(epoll_modify(epoll.get(), pair[1], EPOLLIN, 0).value() == ENOENT);
    CHECK(epoll_remove(epoll.get(), pair[1]).value() == ENOENT);

    // 3. LT可读事件、token与重复注册
    constexpr std::uint64_t token = 0x123456789abcdef0ULL;
    CHECK(!epoll_add(epoll.get(), pair[0], EPOLLIN, token));
    CHECK(epoll_add(epoll.get(), pair[0], EPOLLIN, token).value() == EEXIST);

    epoll_event event{};
    CHECK(::epoll_wait(epoll.get(), &event, 1, 0) == 0);

    CHECK(::send(pair[1], "x", 1, 0) == 1);
    CHECK(::epoll_wait(epoll.get(), &event, 1, 0) == 1);
    CHECK(event.data.u64 == token && (event.events & EPOLLIN) != 0);

    char byte = 0;
    CHECK(::recv(pair[0], &byte, 1, 0) == 1);
    CHECK(::epoll_wait(epoll.get(), &event, 1, 0) == 0);

    // 4. MOD替换为0暂停通知；恢复后LT再次报告
    CHECK(!epoll_modify(epoll.get(), pair[0], 0, token));
    CHECK(::send(pair[1], "y", 1, 0) == 1);
    CHECK(::epoll_wait(epoll.get(), &event, 1, 0) == 0);

    CHECK(!epoll_modify(epoll.get(), pair[0], EPOLLIN, token));
    CHECK(::epoll_wait(epoll.get(), &event, 1, 0) == 1);
    CHECK(event.data.u64 == token);

    // 5. 注销后不满慌就绪
    CHECK(!epoll_remove(epoll.get(), pair[0]));
    CHECK(epoll_remove(epoll.get(), pair[0]).value() == ENOENT);
    CHECK(::epoll_wait(epoll.get(), &event, 1, 0) == 0);

    ::close(pair[0]);
    ::close(pair[1]);
    std::cout << "ok\n";
    return 0;
}
