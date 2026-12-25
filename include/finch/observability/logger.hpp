/*
 * PROJECT : FINCH
 * FILE    : logger.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 结构化日志对外接口
 */

#ifndef LOGGER_HPP
#define LOGGER_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

#include <finch/base/result.hpp>
#include <finch/observability/server_metrics.hpp>

namespace finch::observability {

/** 最低记录级别；off 禁用日志，级别阈值包含更严重事件。 */
enum class Level {
    debug,
    info,
    warn,
    error,
    off
};

/** 固定逻辑模块名，不接收任意用户文本。 */
enum class Module {
    server,
    reactor,
    worker,
    cache
};

/** 固定事件名，描述本机到达的阶段，不证明对端收到。 */
enum class Event {
    server_starting,
    server_started,
    server_stopped,
    server_failed,
    connection_opened,
    connection_closed,
    request_received,
    task_submitted,
    task_rejected,
    cache_lookup,
    query_finished,
    completion_published,
    completion_rejected,
    completion_applied,
    completion_stale,
    output_limited,
    idle_expired,
    request_expired,
    reload_started,
    reload_published,
    reload_unchanged,
    reload_failed
};

/** 稳定错误分类；native_error 另存数字，不记录异常 what() 或路径。 */
enum class Code {
    ok,
    service_load,
    server_io,
    local_exception,
    io_error,
    timeout,
    queue_full,
    queue_closed,
    invalid_task,
    business_error,
    stale_identity,
    output_limit,
    publication_failed,
    protocol_error,
    reload_file,
    reload_busy,
    reload_load,
    reload_incompatible
};

/** 单次查询的缓存状态；not_checked 输出 null，不能推断为 miss。 */
enum class CacheState {
    not_checked,
    disabled,
    miss,
    hit,
    unavailable
};

/** 文件轮转参数；只在指定日志文件时使用，不提供后台线程或时间轮转。 */
struct Rotation final {
    std::size_t max_bytes = 10 * 1024 * 1024; // [2048,1GiB] 单文件上限，完整行写入前判断
    std::size_t max_files = 3;                // [1,20] 归档份数，另有一个当前文件
};

/** 一条结构化日志记录；字段均为拥有值，不保存正文、查询或资源路径。 */
struct Record final {
    Level level = Level::info;                        // 本条级别
    Module module = Module::server;                   // 所属逻辑模块
    Event event = Event::server_started;              // 固定事件名
    Code code = Code::ok;                             // 稳定错误分类
    std::optional<std::uint64_t> reactor_id;          // 所属 reactor 编号，可空
    std::optional<std::uint64_t> connection_id;       // 连接槽编号，可空
    std::optional<std::uint64_t> generation;          // 连接代次，可空
    std::optional<std::uint64_t> request_id;          // 请求号，可空，输出为十进制字符串
    std::optional<std::uint64_t> index_version;       // 快照版本，可空，输出为十进制字符串
    std::optional<std::uint64_t> elapsed_us;          // 单次服务耗时微秒，可空
    std::optional<std::uint64_t> result_count;        // 成功结果数量，可空
    CacheState cache_state = CacheState::not_checked; // 缓存观察值
    int native_error = 0;                             // errno 或业务错误码，正常为 0
};

/**
 * 结构化日志实例：同步 JSON Lines 输出，失败后停用后续写入。
 * 不可复制/移动；并发 enabled/write/failed 安全。
 */
class Logger final {
public:
    /** 创建日志实例；file 为空时复制 stderr，非空时使用大小轮转文件。 */
    [[nodiscard]] static base::Result<std::unique_ptr<Logger>> create(
        Level level, std::string_view file = {}, Rotation rotation = {});

    /** 释放同步实例与独占输出目标。 */
    ~Logger() noexcept;

    Logger(const Logger &) = delete;
    Logger &operator=(const Logger &) = delete;
    Logger(Logger &&) = delete;
    Logger &operator=(Logger &&) = delete;

    /** 线程安全阈值检查；不保证下一刻实例仍健康。 */
    [[nodiscard]] bool enabled(Level level) const noexcept;

    /** 是否已发生输出失败；只由 false 变 true。 */
    [[nodiscard]] bool failed() const noexcept;

    /** 输出一条固定 schema 日志；正常行不超过 2048 字节。 */
    void write(const Record &record) noexcept;

    /** 以 info 级别输出固定的多族指标快照。 */
    void write_metrics(const Snapshot &snapshot, std::uint64_t sample_id) noexcept;

    /** 从有界结果 JSON 中提取 results 数量后写入记录；解析失败则停用日志。 */
    void write_query(Record record, std::string_view body) noexcept;

private:
    struct Impl;
    explicit Logger(std::unique_ptr<Impl> state) noexcept;
    std::unique_ptr<Impl> state_; // 独占实现
};

} // namespace finch::observability

#endif // LOGGER_HPP
