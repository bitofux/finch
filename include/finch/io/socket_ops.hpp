/*
 * PROJECT : FINCH
 * FILE    : socket_ops.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : TCP socket创建与单次收发 
 */

#ifndef SOCKET_OPS_HPP
#define SOCKET_OPS_HPP

#include <cstddef>
#include <string_view>
#include <system_error>

#include <finch/io/unique_fd.hpp>

namespace finch::io {

/**
 * TCP地址族选择，不携带地址、端口或连接状态。
 */
enum class IpFamily {
    v4, // IPv4
    v6  // IPv6
};

/**
 * 单次收发的状态。
 */
enum class IoState {
    progress,    // 本次有进展（含短IO与空请求）
    would_block, // EAGAIN/EWOULDBLOCK，需要等待就绪
    interrupted, // EINTR，由上层决定是否重试
    eof,         // 非空recv返回0，读取方向结束
    error        // 其他errno
};

/**
 * 单次系统收发的值结果，不拥有fd或输入存储。
 */
struct IoResult final {
    IoState state;         // 本次进展/暂不可用/中断/EOF/错误
    std::size_t bytes;     // 本次传输字节数，不是累计量
    std::error_code error; // generic_category下的errno，非错误与EOF为空
};

/**
 * 单次socket调用创建TCP fd，原子设置SOCK_NONBLOCK和SOCK_CLOEXEC。
 */
[[nodiscard]] FdResult open_tcp_socket(IpFamily family = IpFamily::v4) noexcept;

/**
 * 最多一次recv，强制MSG_DONTWAIT，不自动填满缓冲区，不重试EINTR。
 */
[[nodiscard]] IoResult receive_some(int fd, char *destination, std::size_t capacity) noexcept;

/**
 * 最多一次send，使用MSG_DONTWAIT|MSG_NOSIGNAL，不自动补齐短写，不重试EINTR。
 */
[[nodiscard]] IoResult send_some(int fd, std::string_view bytes) noexcept;

} // namespace finch::io

#endif // SOCKET_OPS_HPP
