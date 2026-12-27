/*
 * PROJECT : FINCH
 * FILE    : test_listener.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <variant>

#include <finch/io/listener.hpp>

using namespace finch::io;

// 用一次性客户端fd连接监听端口
int connect_to(std::uint16_t port, int family) {
    const int fd = ::socket(family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    CHECK(fd >= 0);
    sockaddr_in v4{};
    sockaddr_in6 v6{};
    const sockaddr *address = nullptr;
    socklen_t length = 0;
    if (family == AF_INET) {
        v4.sin_family = AF_INET;
        v4.sin_port = htons(port);
        ::inet_pton(AF_INET, "127.0.0.1", &v4.sin_addr);
        address = reinterpret_cast<const sockaddr *>(&v4);
        length = sizeof(v4);
    } else {
        v6.sin6_family = AF_INET6;
        v6.sin6_port = htons(port);
        ::inet_pton(AF_INET6, "::1", &v6.sin6_addr);
        address = reinterpret_cast<const sockaddr *>(&v6);
        length = sizeof(v6);
    }
    const int result = ::connect(fd, address, length);
    CHECK(result == 0 || errno == EINPROGRESS); // 非阻塞连接随后在accept队列中完成
    return fd;
}

int main() {
    // 1. 非法配置在创建前拒绝
    {
        ListenConfig bad;
        bad.address = "";
        CHECK(std::holds_alternative<std::error_code>(Listener::create(bad)));
        bad = ListenConfig{};
        bad.address = "not-an-ip";
        CHECK(std::holds_alternative<std::error_code>(Listener::create(bad)));
        bad = ListenConfig{};
        bad.backlog = 0;
        CHECK(std::holds_alternative<std::error_code>(Listener::create(bad)));
        bad = ListenConfig{};
        bad.family = IpFamily::v6;
        bad.address = "127.0.0.1"; // 地址族与地址不匹配
        CHECK(std::holds_alternative<std::error_code>(Listener::create(bad)));
    }

    // 2. 空监听者：get为-1、port为0、接入返回EBADF
    {
        Listener empty;
        CHECK(empty.get() == -1 && empty.port() == 0);
        CHECK(std::get<std::error_code>(empty.accept_one()).value() == EBADF);
        UniqueFd slots[1];
        const auto batch = empty.accept_into(slots, 1, 1);
        CHECK(batch.stop == AcceptStop::error && batch.error.value() == EBADF);
    }

    // 3. IPv4回环：实际端口、accept队列排空、输出填满、预算耗尽
    {
        ListenConfig config;
        config.port = 0; // 请内核选择端口
        auto created = Listener::create(config);
        CHECK(std::holds_alternative<Listener>(created));
        auto listener = std::get<Listener>(std::move(created));
        CHECK(listener.port() != 0);

        // 没有待接入连接时drained
        UniqueFd none[2];
        const auto empty_batch = listener.accept_into(none, 2, 2);
        CHECK(empty_batch.stop == AcceptStop::drained && empty_batch.accepted == 0);
        CHECK(empty_batch.error.value() == EAGAIN);

        // 三个连接排队：容量2时先output_full，再处理剩余
        const int clients[3] = {connect_to(listener.port(), AF_INET),
            connect_to(listener.port(), AF_INET),
            connect_to(listener.port(), AF_INET)};
        UniqueFd accepted[2];
        const auto first = listener.accept_into(accepted, 2, 8);
        CHECK(first.stop == AcceptStop::output_full && first.accepted == 2 && !first.error);
        CHECK(accepted[0] && accepted[1]);
        CHECK((::fcntl(accepted[0].get(), F_GETFL) & O_NONBLOCK) != 0);
        CHECK((::fcntl(accepted[0].get(), F_GETFD) & FD_CLOEXEC) != 0);

        UniqueFd last[1];
        const auto second = listener.accept_into(last, 1, 8);
        CHECK(second.stop == AcceptStop::output_full && second.accepted == 1);

        // 最后一个连接被取走后队列排空
        UniqueFd third[1];
        const auto drained = listener.accept_into(third, 1, 8);
        CHECK(drained.stop == AcceptStop::drained && drained.accepted == 0);

        // 关闭客户端与监听者
        for (int client : clients) {
            ::close(client);
        }
        CHECK(!listener.close());
        CHECK(listener.get() == -1 && listener.port() == 0);
    }

    // 4. IPv6回环同样是V6ONLY
    {
        ListenConfig config;
        config.family = IpFamily::v6;
        config.address = "::1";
        auto created = Listener::create(config);
        CHECK(std::holds_alternative<Listener>(created));
        auto listener = std::get<Listener>(std::move(created));
        CHECK(listener.port() != 0);
        const int client = connect_to(listener.port(), AF_INET6);
        const auto accepted = listener.accept_one();
        CHECK(std::holds_alternative<UniqueFd>(accepted));
        ::close(client);
    }

    // 5. accept_into预检：槽位非空与非法参数
    {
        ListenConfig config;
        auto listener = std::get<Listener>(Listener::create(config));
        UniqueFd slots[1];
        slots[0] = UniqueFd{::dup(0)};
        const auto busy = listener.accept_into(slots, 1, 1);
        CHECK(busy.stop == AcceptStop::error && busy.error.value() == EINVAL && busy.attempts == 0);
        UniqueFd good[1];
        CHECK(listener.accept_into(good, 1, 0).stop == AcceptStop::error);
        CHECK(listener.accept_into(nullptr, 1, 1).error.value() == EINVAL);
    }

    std::cout << "ok\n";
    return 0;
}
