/*
 * PROJECT : FINCH
 * FILE    : listener.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 非阻塞TCP监听与有界接入实现 
 */
#include <finch/io/listener.hpp>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>
#include <utility>

namespace finch::io {

namespace {

// Linux accept文档允许把EINTR和这些pending network errors按可再试处理；预算限制重试次数
bool retryable(int value) noexcept {
    switch (value) {
        case EINTR:
        case ECONNABORTED:
        case ENETDOWN:
        case EPROTO:
        case ENOPROTOOPT:
        case EHOSTDOWN:
        case ENONET:
        case EHOSTUNREACH:
        case EOPNOTSUPP:
        case ENETUNREACH:
            return true;
        default:
            return false;
    }
}

} // namespace

base::SysResult<Listener> Listener::create(const ListenConfig &config) noexcept {
    // 预检：地址族、backlog、空地址、NUL与过长文本
    if ((config.family != IpFamily::v4 && config.family != IpFamily::v6) || config.backlog <= 0
        || config.address.empty() || config.address.size() >= INET6_ADDRSTRLEN
        || config.address.find('\0') != std::string_view::npos) {
        return base::errno_code(EINVAL);
    }
    // inet_pton要求NUL结尾；有界栈复制，不保存配置借用也不引入分配异常
    std::array<char, INET6_ADDRSTRLEN> text{};
    std::memcpy(text.data(), config.address.data(), config.address.size());
    sockaddr_in v4{};
    sockaddr_in6 v6{};
    const bool ipv6 = config.family == IpFamily::v6;
    v4.sin_family = AF_INET;
    v4.sin_port = htons(config.port);
    v6.sin6_family = AF_INET6;
    v6.sin6_port = htons(config.port);
    const int parsed = ipv6 ? ::inet_pton(AF_INET6, text.data(), &v6.sin6_addr)
                            : ::inet_pton(AF_INET, text.data(), &v4.sin_addr);
    if (parsed != 1) {
        return base::errno_code(parsed == 0 ? EINVAL : errno);
    }

    // 创建socket后逐步配置；任何失败由UniqueFd析构关闭临时资源
    auto opened = open_tcp_socket(config.family);
    if (auto *error = std::get_if<std::error_code>(&opened)) {
        return *error;
    }
    UniqueFd socket{std::move(std::get<UniqueFd>(opened))};
    const int enabled = 1;
    if (ipv6
        && ::setsockopt(socket.get(), IPPROTO_IPV6, IPV6_V6ONLY, &enabled, sizeof(enabled)) < 0) {
        return base::errno_code(errno);
    }
    if (config.reuse_address
        && ::setsockopt(socket.get(), SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled)) < 0) {
        return base::errno_code(errno);
    }
    const auto *address =
        ipv6 ? reinterpret_cast<const sockaddr *>(&v6) : reinterpret_cast<const sockaddr *>(&v4);
    const auto length = static_cast<socklen_t>(ipv6 ? sizeof(v6) : sizeof(v4));
    if (::bind(socket.get(), address, length) < 0 || ::listen(socket.get(), config.backlog) < 0) {
        return base::errno_code(errno);
    }

    // 查询内核实际绑定的端口（配置端口为0时由内核选择）
    sockaddr_storage local{};
    socklen_t local_size = sizeof(local);
    if (::getsockname(socket.get(), reinterpret_cast<sockaddr *>(&local), &local_size) < 0) {
        return base::errno_code(errno);
    }
    if (local.ss_family != (ipv6 ? AF_INET6 : AF_INET) || local_size < length) {
        return base::errno_code(EIO);
    }
    // 复制回匹配类型，避免通过不匹配的C++对象类型读取地址存储
    if (ipv6) {
        std::memcpy(&v6, &local, sizeof(v6));
    } else {
        std::memcpy(&v4, &local, sizeof(v4));
    }
    Listener result;
    result.port_ = ntohs(ipv6 ? v6.sin6_port : v4.sin_port);
    result.socket_ = std::move(socket);
    return result;
}

FdResult Listener::accept_one() const noexcept {
    if (socket_.get() < 0) {
        return base::errno_code(EBADF);
    }
    const int fd = ::accept4(socket_.get(), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0) {
        return base::errno_code(errno);
    }
    return UniqueFd{fd};
}

AcceptBatch Listener::accept_into(
    UniqueFd *destination, std::size_t capacity, std::size_t attempt_budget) const noexcept {
    // 预检：空监听者优先报EBADF；参数非法报EINVAL；前min(capacity, budget)个槽位必须为空
    if (socket_.get() < 0) {
        return {0, 0, AcceptStop::error, base::errno_code(EBADF)};
    }
    if (destination == nullptr || capacity == 0 || attempt_budget == 0) {
        return {0, 0, AcceptStop::error, base::errno_code(EINVAL)};
    }
    for (std::size_t i = 0; i < std::min(capacity, attempt_budget); ++i) {
        if (destination[i]) {
            return {0, 0, AcceptStop::error, base::errno_code(EINVAL)};
        }
    }

    AcceptBatch batch;
    while (batch.attempts < attempt_budget) {
        ++batch.attempts;
        auto result = accept_one();
        if (auto *accepted = std::get_if<UniqueFd>(&result)) {
            destination[batch.accepted++] = std::move(*accepted);
            if (batch.accepted == capacity) {
                batch.stop = AcceptStop::output_full;
                return batch;
            }
        } else {
            const auto error = std::get<std::error_code>(result);
            if (error.value() == EAGAIN || error.value() == EWOULDBLOCK) {
                return {batch.attempts, batch.accepted, AcceptStop::drained, error};
            }
            if (!retryable(error.value())) {
                return {batch.attempts, batch.accepted, AcceptStop::error, error};
            }
        }
    }
    batch.stop = AcceptStop::budget_exhausted;
    return batch;
}

} // namespace finch::io
