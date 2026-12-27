/*
 * PROJECT : FINCH
 * FILE    : epoll_ops.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : Epoll创建与LT注册 
 */

#ifndef EPOLL_OPS_HPP
#define EPOLL_OPS_HPP

#include <cstdint>
#include <system_error>
#include <sys/epoll.h>

#include <finch/io/unique_fd.hpp>

namespace finch::io {

// 支持的LT关注位；0允许暂停普通读写通知，ERR/HUP由内核自动报告
inline constexpr std::uint32_t epoll_interest_mask = EPOLLIN | EPOLLOUT | EPOLLRDHUP;

// 单次epoll_create1(EPOLL_CLOEXEC)，成功fd交给UniqueFd
[[nodiscard]] FdResult create_epoll() noexcept;

// 最多一次EPOLL_CTL_ADD，仅借用epoll与目标fd
[[nodiscard]] std::error_code epoll_add(
    int epoll_fd, int fd, std::uint32_t interests, std::uint64_t token) noexcept;

// 最多一次EPOLL_CTL_MOD，完整替换关注位和token
[[nodiscard]] std::error_code epoll_modify(
    int epoll_fd, int fd, std::uint32_t interests, std::uint64_t token) noexcept;

// 最多一次EPOLL_CTL_DEL，event参数为nullptr，不关闭任意fd
[[nodiscard]] std::error_code epoll_remove(int epoll_fd, int fd) noexcept;

} // namespace finch::io

#endif // EPOLL_OPS_HPP
