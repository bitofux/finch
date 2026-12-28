/*
 * PROJECT : FINCH
 * FILE    : snapshot_reloader.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-28
 * BRIEF   : 重新加载通知到快照发布的控制流程
 */

#ifndef SNAPSHOT_RELOADER_HPP
#define SNAPSHOT_RELOADER_HPP

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include <finch/observability/logger.hpp>
#include <finch/server/online_server.hpp>

namespace finch::server {

/**
 * 把“收到重新加载通知”变成“读控制文件→后台加载→相容检查→显式发布”。
 * 只由创建 OnlineServer 的线程调用，不创建线程。任何失败只写日志并保留当前快照：
 * 控制文件不可读或内容非法、上一次加载未完成、加载或校验失败、配置摘要不相容、服务已停止。
 * server 与 logger 必须覆盖本对象生命期。
 */
class SnapshotReloader final {
public:
    /**
     * control_file 为普通文件路径（不跟随符号链接），内容是一个规范十进制版本号；
     * logger 可为空。
     */
    SnapshotReloader(OnlineServer &server, std::string control_file, observability::Logger *logger);

    /**
     * 收到一次通知：读控制文件并提交后台加载；目标版本就是当前版本时不加载。
     */
    void request();

    /**
     * 取出已完成的加载，相容才发布；没有在途加载或结果未就绪时立即返回。每轮主循环调用。
     */
    void poll();

private:
    void report(observability::Event event,
        observability::Code code,
        observability::Level level,
        std::optional<std::uint64_t> version,
        std::optional<std::uint64_t> elapsed_us = std::nullopt,
        int native_error = 0) const;
    [[nodiscard]] std::uint64_t elapsed_us() const;

    OnlineServer &server_;                            // 借用的在线服务，覆盖本对象生命期
    std::string control_file_;                        // 拥有的控制文件路径
    observability::Logger *logger_;                   // 可空的日志借用
    bool loading_ = false;                            // 是否有已提交、尚未取走的加载
    std::uint64_t requested_ = 0;                     // 在途加载的目标版本
    std::chrono::steady_clock::time_point started_{}; // 在途加载提交时刻，仅用于耗时
};

} // namespace finch::server

#endif // SNAPSHOT_RELOADER_HPP
