/*
 * PROJECT : FINCH
 * FILE    : test_socket_ops.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <variant>

#include <finch/io/socket_ops.hpp>

using namespace finch::io;

int main() {
    // 1. 创建IPv4/IPv6 TCP socket，带NONBLOCK与CLOEXEC
    for (auto family : {IpFamily::v4, IpFamily::v6}) {
        auto result = open_tcp_socket(family);
        CHECK(std::holds_alternative<UniqueFd>(result));
        const auto &fd = std::get<UniqueFd>(result);
        CHECK(fd.get() >= 0);
        CHECK((::fcntl(fd.get(), F_GETFL) & O_NONBLOCK) != 0);
        CHECK((::fcntl(fd.get(), F_GETFD) & FD_CLOEXEC) != 0);
    }

    // 2. 无效参数在进入内核前拒绝
    {
        const auto bad_family = open_tcp_socket(static_cast<IpFamily>(9));
        CHECK(std::holds_alternative<std::error_code>(bad_family));
        CHECK(std::get<std::error_code>(bad_family).value() == EINVAL);

        char buffer[8] = {};
        CHECK(receive_some(-1, buffer, sizeof(buffer)).state == IoState::error);
        CHECK(receive_some(-1, buffer, sizeof(buffer)).error.value() == EBADF);
        CHECK(receive_some(-1, nullptr, 1).error.value() == EBADF);
        CHECK(send_some(-1, "x").error.value() == EBADF);
    }

    // 3. socketpair上的单次非阻塞收发、短IO、EAGAIN、EOF
    {
        int pair[2] = {-1, -1};
        CHECK(::socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        UniqueFd sender{pair[0]};
        UniqueFd receiver{pair[1]};

        const auto empty = send_some(sender.get(), ""); // 空发送是进展0，不是EOF
        CHECK(empty.state == IoState::progress && empty.bytes == 0);

        const auto sent = send_some(sender.get(), "hello");
        CHECK(sent.state == IoState::progress && sent.bytes == 5);

        char small[3] = {};
        const auto first = receive_some(receiver.get(), small, sizeof(small));
        CHECK(first.state == IoState::progress && first.bytes == 3);
        CHECK((std::string{small, 3} == "hel"));

        char rest[8] = {};
        const auto second = receive_some(receiver.get(), rest, sizeof(rest));
        CHECK(second.state == IoState::progress && second.bytes == 2);
        CHECK((std::string{rest, 2} == "lo"));

        const auto blocked = receive_some(receiver.get(), rest, sizeof(rest));
        CHECK(blocked.state == IoState::would_block && blocked.bytes == 0);
        CHECK(blocked.error.value() == EAGAIN);

        // 半关闭后先读到剩余数据，再得到EOF
        CHECK(::shutdown(sender.get(), SHUT_WR) == 0);
        const auto eof = receive_some(receiver.get(), rest, sizeof(rest));
        CHECK(eof.state == IoState::eof && eof.bytes == 0 && !eof.error);

        // 反向仍可发送
        const auto reverse = send_some(receiver.get(), "ok");
        CHECK(reverse.state == IoState::progress && reverse.bytes == 2);
    }

    std::cout << "ok\n";
    return 0;
}
