/*
 * PROJECT : FINCH
 * FILE    : online_server.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 单 Reactor 在线服务
 */

#ifndef ONLINE_SERVER_HPP
#define ONLINE_SERVER_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <system_error>

#include <finch/base/sys_result.hpp>
#include <finch/concurrency/worker_pool.hpp>
#include <finch/io/listener.hpp>
#include <finch/observability/server_metrics.hpp>
#include <finch/server/protocol_connection_config.hpp>
#include <finch/server/reactor_report.hpp>
#include <finch/service/search_service.hpp>

namespace finch::observability {
class Logger;
}

namespace finch::server {

/**
 * 唯一 Reactor 循环的接入策略。
 */
struct OnlineReactorConfig final {
    std::size_t accept_attempt_budget = 16; // 每轮 accept4 尝试上限，范围 [1,1024]
    bool tcp_no_delay = false;              // 新接入 socket 是否设置 TCP_NODELAY
    bool termination_signals = false;       // 创建 worker 前由调用者屏蔽 INT/TERM
    bool reload_signal = false;             // 同一 signalfd 额外接管 SIGUSR1，需 termination_signals
};

/**
 * OnlineServer 启动前固定的完整配置。
 * connection 中的 submitter、logger、日志版本和 SERVER_INFO Body 由 OnlineServer 绑定。
 */
struct OnlineServerConfig final {
    io::ListenConfig listen; // 监听地址、端口与 backlog，默认 loopback 和端口 0
    std::size_t workers = 4; // 固定 worker 数，范围 [1,64]
    std::size_t task_capacity = 128; // 等待任务条目上限，范围 [1,1024]
    std::size_t completion_capacity = 256; // CompletionQueue 条目上限，范围 [1,65536]
    std::size_t completion_budget = 16;    // 每轮最多应用的 Completion 数
    ProtocolConnectionConfig connection = [] {
        ProtocolConnectionConfig value;
        value.max_connections = 256;
        return value;
    }(); // 连接核心配置；总数默认 256
    observability::Logger *logger = nullptr; // 可选稳定日志借用
    OnlineReactorConfig reactor;             // 单 Reactor 接入策略
};

/**
 * 创建线程取得的 OnlineServer 运行报告。
 * 运行时是值快照，停止后 worker 和 Reactor 均已静止。
 */
struct OnlineServerReport final {
    std::size_t accepted = 0;              // accept 成功数
    std::size_t rejected = 0;              // 接入阶段拒绝数
    concurrency::WorkerPoolReport workers; // worker 执行统计
    ReactorReport reactor;                 // 连接核心与 Reactor 统计
    std::error_code first_error;           // Reactor 或结果发布首因
    bool stopped = false;                  // 是否已完成停止屏障
};

/**
 * 由创建线程串行驱动的单 Reactor 在线服务。
 * 所有公共接口与析构都必须在创建线程调用，不创建额外 I/O 线程。
 */
class OnlineServer final {
public:
    /**
     * 校验配置、创建固定资源、打开监听并进入 running 状态。
     * service 为空、配置非法或资源初始化失败时返回错误码，不返回半初始化对象。
     */
    [[nodiscard]] static base::SysResult<std::unique_ptr<OnlineServer>> create(
        std::unique_ptr<service::SearchService> service, OnlineServerConfig config = {});

    // 析构时执行立即停止；重复 stop 幂等
    ~OnlineServer() noexcept;
    OnlineServer(const OnlineServer &) = delete;
    OnlineServer &operator=(const OnlineServer &) = delete;
    OnlineServer(OnlineServer &&) = delete;
    OnlineServer &operator=(OnlineServer &&) = delete;

    // 实际监听端口；关闭监听后返回 0
    [[nodiscard]] std::uint16_t port() const noexcept;

    // 创建线程串行观察首个 SIGINT/SIGTERM；0 表示尚未收到
    [[nodiscard]] int shutdown_signal() const noexcept;

    /**
     * 创建线程取走并清零自上次调用起收到的重新加载通知数；通知不等于加载结果，不停止服务。
     */
    [[nodiscard]] std::size_t take_reload_requests() noexcept;

    /**
     * 创建线程为指定版本构造加载请求，沿服务的快照目录与预算。
     */
    [[nodiscard]] base::Result<snapshot::SnapshotLoadRequest> snapshot_request(
        std::uint64_t version) const;

    /**
     * 候选与当前快照的搜索/推荐配置摘要都一致时才相容。
     */
    [[nodiscard]] bool snapshot_compatible(
        const snapshot::SnapshotHandle &candidate) const noexcept;

    /**
     * 创建线程提交拥有加载请求；已停止或进入 shutdown 时返回 stopped。
     */
    [[nodiscard]] snapshot::SnapshotLoadSubmit try_load_snapshot(
        snapshot::SnapshotLoadRequest request);

    /**
     * 创建线程取加载完成值；停止后仍可取。
     */
    [[nodiscard]] std::optional<snapshot::SnapshotLoadCompletion> take_loaded_snapshot();

    /**
     * 创建线程取当前拥有句柄，可保存为回滚目标。
     */
    [[nodiscard]] snapshot::SnapshotHandle current_snapshot() const noexcept;

    /**
     * 创建线程显式发布完整候选；已停止或进入 shutdown 时返回 ECANCELED。
     */
    [[nodiscard]] base::SysResult<snapshot::SnapshotPublishResult> publish_snapshot(
        snapshot::SnapshotHandle candidate) noexcept;

    /**
     * 推进一轮有限工作：接入、连接 I/O、期限检查、Completion 应用和指标采样。
     * timeout_ms 范围为 [0,100]；收到终止信号后不继续接入并保持信号值。
     */
    [[nodiscard]] std::error_code run_once(int timeout_ms);

    /**
     * 关闭监听、停止任务/结果准入，在同一绝对期限内排空在途响应，
     * 再完整 join worker 并释放 fd。timeout_ms 范围 [0,86400000]。
     */
    [[nodiscard]] std::error_code shutdown(std::int64_t timeout_ms = 1000);

    /**
     * 立即关闭监听、停止任务/结果准入、关闭连接、完整 join worker 并释放 fd。
     * 幂等，返回首次停止错误；不等待已排空网络响应。
     */
    [[nodiscard]] std::error_code stop();

    // 创建线程复制当前报告；若核心仍在，先采样连接指标
    [[nodiscard]] OnlineServerReport report() const;

    // 创建线程顺序采样组件指标，返回无借用值
    [[nodiscard]] observability::Snapshot metrics() const;

private:
    struct Impl;
    explicit OnlineServer(std::unique_ptr<Impl> state) noexcept;

    std::unique_ptr<Impl> state_; // 独占 Reactor、worker、服务与全部资源
};

} // namespace finch::server

#endif // ONLINE_SERVER_HPP
