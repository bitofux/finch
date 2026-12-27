/*
 * PROJECT : FINCH
 * FILE    : protocol_connection_core.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 单reactor连接核心
 */

#ifndef PROTOCOL_CONNECTION_CORE_HPP
#define PROTOCOL_CONNECTION_CORE_HPP

#include <atomic>
#include <cstdint>
#include <memory>

#include <finch/server/protocol_connection_config.hpp>
#include <finch/server/reactor_report.hpp>

namespace finch::io {
class UniqueFd;
}

namespace finch::service {
class RoutedCompletion;
}

namespace finch::server {

/**
 * 所属 I/O 线程独占的连接核心。
 * 拥有固定连接槽、身份表和期限集合，借用 epoll、timerfd、配置与报告，不创建线程。
 */
class ProtocolConnectionCore final {
public:
    /**
     * 校验配置并创建连接核心；epoll/timerfd 非法或配置非法时抛 std::invalid_argument。
     */
    ProtocolConnectionCore(int epoll,
        int timer,
        const ProtocolConnectionConfig &config,
        ReactorReport &report,
        const std::atomic<std::int64_t> &drain_requested);
    ~ProtocolConnectionCore() noexcept;

    ProtocolConnectionCore(const ProtocolConnectionCore &) = delete;
    ProtocolConnectionCore &operator=(const ProtocolConnectionCore &) = delete;
    ProtocolConnectionCore(ProtocolConnectionCore &&) = delete;
    ProtocolConnectionCore &operator=(ProtocolConnectionCore &&) = delete;

    /**
     * 观察排空截止点并判断是否已无活跃连接；首次观察关闭空闲/半包连接。
     */
    [[nodiscard]] bool drained();

    /**
     * 接管一个已接受 fd，分配连接槽与身份并注册到 epoll。
     * 槽满时关闭 source 并计 rejected；epoll 注册失败时撤销身份并抛出系统异常。
     */
    void admit(io::UniqueFd &source);

    /**
     * 开始新一轮处理：清理到期连接，重置 serviced，推进上一轮标记为 runnable 的连接。
     * 返回本轮是否服务过连接。
     */
    [[nodiscard]] bool prepare_round();

    /**
     * 按当前单调时钟清理到期连接，并把 timerfd 重设到最早期限。
     */
    void check_deadlines();

    /**
     * 按非零 epoll token 分派事件；未知、陈旧或已服务连接忽略。
     */
    void dispatch(std::uint64_t token, std::uint32_t events);

    /**
     * 校验路由身份、连接状态和等待请求后应用一个 Completion。
     */
    void complete(const service::RoutedCompletion &result);

    /**
     * 把已关闭和活跃连接的 I/O 指标复制到报告。
     */
    void observe_metrics() noexcept;

    /**
     * 由所属线程撤销身份、移除 epoll 并关闭全部剩余连接。
     */
    void close() noexcept;

private:
    class Impl;
    std::unique_ptr<Impl> impl_; // 独占连接槽、身份表和连接状态
};

} // namespace finch::server

#endif // PROTOCOL_CONNECTION_CORE_HPP
