/*
 * PROJECT : FINCH
 * FILE    : gateway_task.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关单连接处理与线程池任务
 */

#ifndef GATEWAY_TASK_HPP
#define GATEWAY_TASK_HPP

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

#include <finch/concurrency/worker_pool.hpp> // 复用 finch::concurrency::WorkerTask
#include <finch/gateway/translate.hpp>
#include <finch/io/unique_fd.hpp>

namespace finch::gateway {

/**
 * 网关处理连接的只读配置，所有任务共享。
 */
struct GatewayConfig final {
    std::string backend_host = "127.0.0.1";  // 后端数字 IP，传给 protocol::exchange
    std::uint16_t backend_port = 0;          // 后端端口，必须非零
    std::uint64_t read_timeout_ms = 5000;    // 读完请求头的总期限，从开始处理起算
    std::uint64_t backend_timeout_ms = 3000; // 访问后端的总期限（连接、发送、接收共用）
    std::uint64_t write_timeout_ms = 5000;   // 写完响应的总期限
};

/**
 * 一次连接的处理结果分类。
 */
enum class Outcome {
    ok,             // 200，含 /healthz
    rejected,       // 网关自己拒绝（解析失败、404、参数错误）
    backend_error,  // 后端返回 error_response，或访问后端失败（502/503/504 等）
    read_timeout,   // 读请求头超过期限，已回 408
    client_closed,  // 对端在请求头读完前关闭或出错，未写响应
    write_failed,   // 响应写入失败或超过写期限
    overloaded      // 队列满或进程停止中，未读请求直接回 503
};

/**
 * 一次连接的访问记录，不含查询内容，只记字节数。
 */
struct AccessRecord final {
    std::string request_id;        // 对外的 X-Request-Id：客户端给的合法值，或网关生成的 gw-<16位十六进制>
    std::uint64_t frame_id = 0;    // 发给后端的帧 request_id；0 表示没有访问后端
    int status = 0;                // 回给客户端的 HTTP 状态；0 表示没有写任何响应
    std::uint64_t query_bytes = 0; // 查询参数 q/key 的字节数；没有为 0
    std::uint64_t backend_us = 0;  // 访问后端耗时微秒；没访问为 0
    std::uint64_t total_us = 0;    // 从开始处理到结束的总耗时微秒
    Outcome outcome = Outcome::client_closed; // 处理结果分类
    std::string path;              // 请求路径；解析失败时为空
};

/**
 * 所有任务共享的运行上下文；调用者保证其生命周期长于全部任务。
 */
struct GatewayContext final {
    GatewayConfig config;                         // 只读配置
    std::atomic<std::uint64_t> next_frame_id{1};  // 发往后端的帧编号，原子自增，永不为 0
    std::atomic<std::uint64_t> next_request_seq{1}; // 生成 gw- 请求号用的序号
    std::function<void(const AccessRecord &)> on_access; // 每个连接处理完调用一次，可为空；须线程安全
    std::atomic<bool> stopping{false};            // 停止中：尚未开始处理的连接直接 503
};

/**
 * 处理一个已 accept 的连接并关闭它：读请求头 → 解析 → 路由翻译 → 访问后端 → 写响应。
 * 失败都转成 HTTP 响应或静默关闭；任何异常都被吞掉并按 500 处理，不向调用者抛出。
 * client 须为非阻塞 socket。
 */
[[nodiscard]] AccessRecord serve_connection(io::UniqueFd client, GatewayContext &context) noexcept;

/**
 * 不读请求，非阻塞写一次 503 后关闭连接（尽力而为，写不完就丢）。
 * 用于队列满与停止中；不调用 on_access，由调用者处理返回的记录。
 */
[[nodiscard]] AccessRecord reject_overloaded(io::UniqueFd client, GatewayContext &context) noexcept;

/**
 * 线程池任务：持有已接入的连接，execute 调用 serve_connection 并把记录交给 context.on_access。
 */
class GatewayTask final : public concurrency::WorkerTask {
public:
    // 接管 client；context 由调用者保证存活
    GatewayTask(io::UniqueFd client, GatewayContext &context) noexcept
        : client_(std::move(client)), context_(context) {}

    void execute() override;

    // 交出连接；仅用于提交被线程池拒绝之后
    [[nodiscard]] io::UniqueFd release() noexcept {
        return std::move(client_);
    }

private:
    io::UniqueFd client_;      // 独占的客户端连接
    GatewayContext &context_;  // 共享上下文引用，不拥有
};

} // namespace finch::gateway

#endif // GATEWAY_TASK_HPP
