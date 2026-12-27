/*
 * PROJECT : FINCH
 * FILE    : test_client.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 协议客户端单次交换测试
 */

#include "../support/check.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdint>
#include <functional>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include <finch/io/unique_fd.hpp>
#include <finch/protocol/client.hpp>
#include <finch/protocol/frame_codec.hpp>

using namespace finch::protocol;

namespace {

void put_be(std::string &bytes, std::size_t offset, std::size_t width, std::uint64_t value) {
    for (std::size_t i = width; i != 0; --i) {
        bytes[offset + i - 1] = static_cast<char>(value % 256);
        value /= 256;
    }
}

std::string wire(MessageType type, std::uint16_t status, std::uint64_t id,
    const std::string &body) {
    std::string bytes = "FINC";
    bytes.resize(24, '\0');
    bytes[4] = 1;
    bytes[5] = 24;
    put_be(bytes, 6, 2, static_cast<std::uint16_t>(type));
    put_be(bytes, 10, 2, status);
    put_be(bytes, 12, 4, body.size());
    put_be(bytes, 16, 8, id);
    return bytes + body;
}

void receive_exact(int fd, std::string &bytes, std::size_t size) {
    bytes.assign(size, '\0');
    std::size_t offset = 0;
    while (offset < size) {
        const auto received = ::recv(fd, bytes.data() + offset, size - offset, 0);
        CHECK(received > 0);
        offset += static_cast<std::size_t>(received);
    }
}

void send_all(int fd, const std::string &bytes) {
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto sent = ::send(fd, bytes.data() + offset, bytes.size() - offset, MSG_NOSIGNAL);
        CHECK(sent > 0);
        offset += static_cast<std::size_t>(sent);
    }
}

// 启动一次性的阻塞 loopback 对端，返回端口并保留线程供 join
std::uint16_t serve_once(std::thread &peer, std::function<void(int)> handler) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    CHECK(fd >= 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(::bind(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0);
    socklen_t length = sizeof(address);
    CHECK(::getsockname(fd, reinterpret_cast<sockaddr *>(&address), &length) == 0);
    CHECK(::listen(fd, 1) == 0);
    peer = std::thread([fd, handler] {
        const int client = ::accept(fd, nullptr, nullptr);
        if (client >= 0) {
            handler(client);
            ::close(client);
        }
        ::close(fd);
    });
    return ntohs(address.sin_port);
}

finch::base::Result<Frame> exchange_with(const std::string &response,
    const Frame &request,
    bool split = false) {
    std::thread peer;
    const auto port = serve_once(peer, [&](int client) {
        char buffer[1024];
        const auto count = ::recv(client, buffer, sizeof buffer, 0);
        CHECK(count > 0);
        if (split && response.size() > 12) {
            send_all(client, response.substr(0, 12));
            send_all(client, response.substr(12));
        } else {
            send_all(client, response);
        }
    });
    ClientConfig config;
    config.port = port;
    config.timeout_ms = 1000;
    auto result = exchange(config, request);
    peer.join();
    return result;
}

} // namespace

int main() {
    const Frame ping{MessageType::ping, 0, 7, "{}"};

    // 1. 配置与请求在创建 socket 前拒绝
    {
        auto invalid_port = exchange({}, ping);
        CHECK(!invalid_port && invalid_port.error().context == "client.config");
        ClientConfig config;
        config.port = 1;
        config.host = "localhost";
        CHECK(!exchange(config, ping));
        config.host = "127.0.0.1";
        config.timeout_ms = 0;
        CHECK(!exchange(config, ping));
        config.timeout_ms = 86400001;
        CHECK(!exchange(config, ping));
        config.timeout_ms = 1000;
        config.max_response_bytes = 1;
        CHECK(!exchange(config, ping));
        config.max_response_bytes = frame_max_body_bytes + 1;
        CHECK(!exchange(config, ping));
        config.max_response_bytes = frame_max_body_bytes;
        auto direction = exchange(config, Frame{MessageType::pong, 0, 1, "{}"});
        CHECK(!direction && direction.error().context == "client.request");
    }

    // 2. 正常 PONG：分片响应、关联号与原始 Body 保留
    {
        const auto response = wire(MessageType::pong, 0, 7, "{}");
        auto result = exchange_with(response, ping, true);
        CHECK(result);
        CHECK(result.value().message_type == MessageType::pong);
        CHECK(result.value().request_id == 7);
        CHECK(result.value().body == "{}");
    }

    // 3. 有效 ERROR_RESPONSE 由客户端完整返回，交由上层按 status 处理
    {
        const auto response =
            wire(MessageType::error_response, 1, 7, R"({"message":"invalid request"})");
        auto result = exchange_with(response, ping);
        CHECK(result);
        CHECK(result.value().message_type == MessageType::error_response);
        CHECK(result.value().status == 1);
    }

    // 4. 错关联号、错类型和帧后多余字节均拒绝
    {
        auto id = exchange_with(wire(MessageType::pong, 0, 8, "{}"), ping);
        CHECK(!id && id.error().context == "client.response");
        auto type = exchange_with(wire(MessageType::server_info_response, 0, 7, "{}"), ping);
        CHECK(!type && type.error().context == "client.response");
        auto extra = exchange_with(wire(MessageType::pong, 0, 7, "{}") + "x", ping);
        CHECK(!extra && extra.error().context == "client.response");
    }

    std::cout << "ok\n";
    return 0;
}
