/*
 * PROJECT : FINCH
 * FILE    : client.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 协议客户端单次交换实现
 */

#include <finch/protocol/client.hpp>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <string_view>
#include <sys/socket.h>
#include <system_error>
#include <utility>
#include <variant>

#include <finch/io/buffer.hpp>
#include <finch/io/socket_ops.hpp>
#include <finch/io/unique_fd.hpp>
#include <finch/protocol/frame_codec.hpp>

namespace finch::protocol {

namespace {

using Clock = std::chrono::steady_clock;

struct Failure final {
    base::Error error;
};

[[noreturn]] void fail(const char *context, std::string message) {
    throw Failure{{std::move(message), context}};
}

[[noreturn]] void system_failure(const char *context) {
    throw Failure{{std::error_code(errno, std::generic_category()).message(), context}};
}

void check_time(Clock::time_point end) {
    if (Clock::now() >= end) {
        fail("client.timeout", "请求总期限已到");
    }
}

void wait(int fd, short events, Clock::time_point end) {
    for (;;) {
        check_time(end);
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   end - Clock::now())
                                   .count();
        pollfd item{fd, events, 0};
        const int result =
            ::poll(&item, 1, static_cast<int>(remaining > 0 ? remaining + 1 : 1));
        if (result < 0 && errno == EINTR) {
            continue;
        }
        if (result < 0) {
            system_failure("client.poll");
        }
        check_time(end);
        if (!result) {
            continue;
        }
        if (item.revents & POLLNVAL) {
            fail("client.poll", "无效 socket");
        }
        // HUP/ERR 也交回实际 I/O 或 SO_ERROR，不把就绪当成业务成功
        if (item.revents & (events | POLLHUP | POLLERR)) {
            return;
        }
    }
}

struct Address final {
    sockaddr_storage storage{};   // 已解析的 IPv4/IPv6 地址
    socklen_t length = 0;         // storage 中有效字节数
    io::IpFamily family = io::IpFamily::v4; // socket 地址族
};

void validate(const ClientConfig &config) {
    if (!config.port || !config.timeout_ms || config.timeout_ms > 86400000
        || config.max_response_bytes < 2 || config.max_response_bytes > frame_max_body_bytes
        || config.host.empty() || config.host.find('\0') != std::string::npos) {
        fail("client.config", "非法客户端配置");
    }
}

Address resolve(const ClientConfig &config) {
    Address out;
    sockaddr_in ipv4{};
    ipv4.sin_family = AF_INET;
    ipv4.sin_port = htons(config.port);
    if (::inet_pton(AF_INET, config.host.c_str(), &ipv4.sin_addr) == 1) {
        std::memcpy(&out.storage, &ipv4, sizeof(ipv4));
        out.length = sizeof(ipv4);
        out.family = io::IpFamily::v4;
        return out;
    }
    sockaddr_in6 ipv6{};
    ipv6.sin6_family = AF_INET6;
    ipv6.sin6_port = htons(config.port);
    if (::inet_pton(AF_INET6, config.host.c_str(), &ipv6.sin6_addr) == 1) {
        std::memcpy(&out.storage, &ipv6, sizeof(ipv6));
        out.length = sizeof(ipv6);
        out.family = io::IpFamily::v6;
        return out;
    }
    fail("client.config", "host 须为数字 IPv4 或 IPv6");
}

void connect_by(int fd, const Address &address, Clock::time_point end) {
    check_time(end);
    if (::connect(fd, reinterpret_cast<const sockaddr *>(&address.storage), address.length) >= 0) {
        return;
    }
    if (errno != EINPROGRESS && errno != EINTR) {
        system_failure("client.connect");
    }
    wait(fd, POLLOUT, end);
    int error = 0;
    socklen_t size = sizeof(error);
    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0) {
        system_failure("client.connect");
    }
    if (error) {
        errno = error;
        system_failure("client.connect");
    }
}

void send_all(int fd, const std::string &wire, Clock::time_point end) {
    std::size_t offset = 0;
    while (offset < wire.size()) {
        check_time(end);
        const auto result = io::send_some(fd, std::string_view(wire).substr(offset));
        if (result.state == io::IoState::progress) {
            if (!result.bytes) {
                fail("client.send", "发送无进展");
            }
            offset += result.bytes;
        } else if (result.state == io::IoState::interrupted) {
            continue;
        } else if (result.state == io::IoState::would_block) {
            wait(fd, POLLOUT, end);
        } else {
            fail("client.send", result.error.message());
        }
    }
}

// 读到恰好一帧响应；多余字节、关联号或类型不符都视为非法
Frame receive_response(int fd,
    const ClientConfig &config,
    const Frame &request,
    MessageType response_type,
    Clock::time_point end) {
    io::Buffer input(frame_header_bytes + config.max_response_bytes);
    std::array<char, 4096> bytes{};
    for (;;) {
        check_time(end);
        auto decoded = decode_next(input, ReceiveRole::client, config.max_response_bytes);
        if (auto *frame = std::get_if<Frame>(&decoded)) {
            if (input.readable_bytes() || frame->request_id != request.request_id
                || (frame->message_type != response_type
                    && frame->message_type != MessageType::error_response)
                || validate_frame(*frame, ReceiveRole::client, config.max_response_bytes)) {
                fail("client.response", "响应类型、关联号、Body 或帧余量非法");
            }
            check_time(end);
            return std::move(*frame);
        }
        if (std::holds_alternative<DecodeError>(decoded)) {
            fail("client.response", "响应头非法或超预算");
        }
        const auto room = input.max_bytes() - input.readable_bytes();
        if (!room) {
            fail("client.response", "响应超预算");
        }
        check_time(end);
        const auto received =
            io::receive_some(fd, bytes.data(), std::min(room, bytes.size()));
        if (received.state == io::IoState::progress) {
            if (!input.append(std::string_view{bytes.data(), received.bytes})) {
                fail("client.response", "响应 Buffer 超限");
            }
        } else if (received.state == io::IoState::eof) {
            fail("client.eof", "响应未完整时对端关闭");
        } else if (received.state == io::IoState::interrupted) {
            continue;
        } else if (received.state == io::IoState::would_block) {
            wait(fd, POLLIN, end);
        } else {
            fail("client.recv", received.error.message());
        }
    }
}

} // namespace

base::Result<Frame> exchange(const ClientConfig &config, const Frame &request) {
    using Result = base::Result<Frame>;
    try {
        validate(config);
        const auto address = resolve(config);
        auto encoded = encode_frame(request, ReceiveRole::server);
        const auto *wire = std::get_if<std::string>(&encoded);
        if (!wire) {
            fail("client.request", "请求不符合帧协议");
        }
        const auto expected = response_type_for(request.message_type);
        if (!expected) {
            fail("client.request", "非法请求类型");
        }
        const auto response_type = *expected;
        const auto end = Clock::now() + std::chrono::milliseconds(config.timeout_ms);
        auto opened = io::open_tcp_socket(address.family);
        if (auto *error = std::get_if<std::error_code>(&opened)) {
            errno = error->value();
            system_failure("client.socket");
        }
        auto socket = std::move(std::get<io::UniqueFd>(opened));
        connect_by(socket.get(), address, end);
        send_all(socket.get(), *wire, end);
        return Result::success(receive_response(socket.get(), config, request, response_type, end));
    } catch (const Failure &failure) {
        return Result::failure(failure.error);
    }
}

} // namespace finch::protocol
