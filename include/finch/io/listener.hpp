/*
 * PROJECT : FINCH
 * FILE    : listener.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 非阻塞TCP监听与有界接入实现 
 */

#ifndef LISTENER_HPP
#define LISTENER_HPP

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>

#include <finch/base/sys_result.hpp>
#include <finch/io/socket_ops.hpp>
#include <finch/io/unique_fd.hpp>

namespace finch::io {

/**
 * 监听配置；address在create调用期间借用，不保存。
 */
struct ListenConfig final {
    IpFamily family = IpFamily::v4;         // 地址族，须与address匹配；IPv6强制V6ONLY
    std::string_view address = "127.0.0.1"; // 数值地址，拒绝空值、NUL、DNS和过长的文本
    std::uint16_t port = 0;                 // 主机字节序，0表示由内核选择端口
    int backlog = 128;                      // 正的listen队列请求，实际值可能被内核截断
    bool reuse_address = false;             // 是否设置SO_REUSEADDR
};

/**
 * 批次接入的停止原因；满槽与预算耗尽不证明队列已空。
 */
enum class AcceptStop {
    drained,          // accept4返回EAGAIN，监听队列暂时排空
    output_full,      // 填满调用方提供的槽位
    budget_exhausted, // 实际尝试次数达到预算
    error             // 参数或终止性系统错误
};

/**
 * 一次accept_into的统计；已成功接入的fd在调用方槽位里。
 */
struct AcceptBatch final {
    std::size_t attempts = 0;            // 实际调用accept4的次数，含失败与EINTR
    std::size_t accepted = 0;            // destination[0, accepted)为新fd，其余槽位保持
    AcceptStop stop = AcceptStop::error; // 批次停止原因
    std::error_code error{};             // drained保存EAGAIN错误，error保存原errno，其余为空
};

/**
 * 独占一个非阻塞TCP监听socket，不可复制、可移动；资源归属一个I/O线程。
 */
class Listener final {
public:
    // 空监听者：接入返回EBADF
    Listener() noexcept = default;
    Listener(const Listener &) = delete;
    Listener &operator=(const Listener &) = delete;
    Listener(Listener &&) noexcept = default;
    Listener &operator=(Listener &&) noexcept = default;

    /**
     * 校验数值地址，创建NONBLOCK/CLOEXEC socket，再setsockopt、bind、listen并查询实际端口。
     */
    [[nodiscard]] static base::SysResult<Listener> create(const ListenConfig &config) noexcept;

    // 借用监听fd；为空时为-1
    [[nodiscard]] int get() const & noexcept {
        return socket_.get();
    }

    int get() const && = delete;

    // 内核实际本地端口，主机字节序；为空时为0
    [[nodiscard]] std::uint16_t port() const noexcept {
        return socket_ ? port_ : 0;
    }

    // 关闭监听fd一次，不关闭已交付连接
    [[nodiscard]] std::error_code close() noexcept {
        return socket_.close();
    }

    /**
     * 单次accept4(nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC)。
     */
    [[nodiscard]] FdResult accept_one() const noexcept;

    /**
     * 向调用方空槽位接入，按实际accept4尝试次数限制一批工作，不动态分配。
     */
    [[nodiscard]] AcceptBatch accept_into(
        UniqueFd *destination, std::size_t capacity, std::size_t attempt_budget) const noexcept;

private:
    UniqueFd socket_{};      // 唯一监听fd拥有者
    std::uint16_t port_ = 0; // 成功getsockname得到的端口
};

} // namespace finch::io

#endif // LISTENER_HPP
