/*
 * PROJECT : FINCH
 * FILE    : server_metrics.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 服务指标基础
 */

#ifndef SERVER_METRICS_HPP
#define SERVER_METRICS_HPP

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <mutex>

namespace finch::observability {

/** 无符号累计饱和相加；不回绕。 */
[[nodiscard]] constexpr std::uint64_t add(std::uint64_t value, std::uint64_t delta) noexcept {
    return delta > std::numeric_limits<std::uint64_t>::max() - value
               ? std::numeric_limits<std::uint64_t>::max()
               : value + delta;
}

/** 六个延迟桶的五个包含端点上界，单位微秒。 */
inline constexpr std::array<std::uint64_t, 5> latency_bounds_us{100, 1000, 10000, 100000, 1000000};

/** 单组查询延迟统计；调用方拥有，不自带并发同步。 */
struct Latency final {
    std::uint64_t count = 0;                // 已观察次数
    std::uint64_t failures = 0;             // 其中非成功结果次数
    std::uint64_t sum_us = 0;               // 微秒耗时总和
    std::uint64_t max_us = 0;               // 微秒耗时最大值
    std::array<std::uint64_t, 6> buckets{}; // 六桶次数；每次只进一个桶

    /** 记录一次非负微秒耗时；失败也计延迟。 */
    void observe(std::uint64_t elapsed_us, bool success) noexcept;
};

/** 两种生产查询类型。 */
enum class QueryKind {
    search,
    suggest
};

/** 同一收集器锁下复制的查询统计。 */
struct QueryTotals final {
    Latency search;                 // SEARCH 延迟
    Latency suggest;                // SUGGEST 延迟
    bool collection_failed = false; // 统计记录本身是否发生异常
};

/**
 * 线程安全的查询统计收集器；record/snapshot 可并发。
 */
class QueryCounters final {
public:
    /** 记录一次查询；除零外不抛异常，异常只置 collection_failed。 */
    void record(QueryKind kind, std::uint64_t elapsed_us, bool success) noexcept;

    /** 在锁内复制当前两组统计与失败标志。 */
    [[nodiscard]] QueryTotals snapshot() const;

private:
    mutable std::mutex mutex_;        // 保护 totals_
    QueryTotals totals_;              // 当前聚合值
    std::atomic<bool> failed_{false}; // 异常标记，锁失败时也可设置
};

/** 单连接 I/O 累计值。 */
struct ConnectionIo final {
    std::uint64_t received_bytes = 0;    // 实际 recv 字节
    std::uint64_t sent_bytes = 0;        // 实际 send 字节
    std::uint64_t input_high_bytes = 0;  // 输入缓冲历史峰值
    std::uint64_t output_high_bytes = 0; // 输出缓冲历史峰值
};

/** 来自只读索引清单的元数据。 */
struct Index final {
    std::uint64_t version = 0;              // 快照版本
    std::uint64_t documents = 0;            // 搜索文档数
    std::uint64_t terms = 0;                // 搜索词项数
    std::uint64_t recommendation_terms = 0; // 推荐词项数
};

/** 一次服务指标快照；各组件采样时点可以不同。 */
struct Snapshot final {
    struct Connections {
        std::uint64_t accepted = 0; // 已 accept
        std::uint64_t rejected = 0; // 接入前拒绝
        std::uint64_t admitted = 0; // 已注册
        std::uint64_t closed = 0;   // 注册后关闭
        std::uint64_t active = 0;   // 当前活跃数
    } connections;

    struct Network {
        ConnectionIo io;                   // 字节累计值
        std::uint64_t input_bytes = 0;     // 当前输入缓冲可读字节总量
        std::uint64_t output_bytes = 0;    // 当前输出缓冲可读字节总量
        std::uint64_t protocol_errors = 0; // 协议错误次数
    } network;

    struct Requests {
        std::array<std::uint64_t, 4> by_type{};   // PING/INFO/SEARCH/SUGGEST 次数
        std::array<std::uint64_t, 7> responses{}; // status 0..6 响应入队次数
        std::uint64_t drained = 0;                // 输出排空次数
    } requests;

    struct Queues {
        std::uint64_t tasks = 0;         // 等待任务数
        std::uint64_t task_capacity = 0; // 任务槽容量
        std::uint64_t completions = 0;   // 结果队列深度
    } queues;

    struct Workers {
        std::uint64_t count = 0;     // 固定 worker 数
        std::uint64_t busy = 0;      // 正在 execute 的数量
        std::uint64_t succeeded = 0; // 正常返回次数
        std::uint64_t failed = 0;    // 异常返回次数
    } workers;

    QueryTotals queries; // 查询统计

    struct Cache {
        std::uint64_t hits = 0;      // 命中数
        std::uint64_t misses = 0;    // 未命中数
        std::uint64_t evictions = 0; // 淘汰数
        std::uint64_t entries = 0;   // 当前条目数
        std::uint64_t bytes = 0;     // 当前占用字节
    } cache;

    Index index; // 只读索引元数据

    struct Shutdown {
        bool started = false;                    // 已开始关闭
        bool finished = false;                   // 已完成关闭屏障
        std::uint64_t elapsed_us = 0;            // 关闭耗时微秒
        std::uint64_t drain_timeouts = 0;        // 网络排空超时数
        std::uint64_t drain_responses = 0;       // 网络排空完成数
        std::uint64_t stale_completions = 0;     // 陈旧结果数
        std::uint64_t discarded_completions = 0; // 停止后丢弃结果数
    } shutdown;
};

} // namespace finch::observability

#endif // SERVER_METRICS_HPP
