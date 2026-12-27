/*
 * PROJECT : FINCH
 * FILE    : search_job.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : Worker查询任务与请求提交者 
 */

#ifndef SEARCH_JOB_HPP
#define SEARCH_JOB_HPP

#include <atomic>
#include <memory>

#include <finch/concurrency/worker_pool.hpp>
#include <finch/observability/logger.hpp>
#include <finch/observability/server_metrics.hpp>
#include <finch/server/completion_wakeup.hpp>
#include <finch/service/routed_payload.hpp>
#include <finch/service/search_service.hpp>

namespace finch::server {

/**
 * 在 worker 线程执行一次 SEARCH/SUGGEST，生成带路由身份的结果并回投。
 * 只借用服务和结果目标，不持有 Connection、socket 或 fd。
 */
class SearchJob final : public concurrency::WorkerTask {
public:
    SearchJob(const service::SearchService &service,
        CompletionTarget target,
        std::atomic<int> &error,
        observability::Logger *logger,
        observability::QueryCounters &metrics,
        std::unique_ptr<service::RoutedSearchTask> task);

    SearchJob(const SearchJob &) = delete;
    SearchJob &operator=(const SearchJob &) = delete;
    ~SearchJob() noexcept override = default;

    // 执行查询、构造结果、入队并通知 eventfd；异常隔离为发布首因
    void execute() override;

    // 提交被拒绝时取回尚未执行的请求；执行后或已取回返回空
    [[nodiscard]] std::unique_ptr<service::RoutedSearchTask> take_task() noexcept;

private:
    void run();

    const service::SearchService &service_;           // 只读服务借用，覆盖 worker 执行
    CompletionTarget target_;                         // 结果队列与 eventfd 借用
    std::atomic<int> &error_;                         // 发布失败首因，由 OnlineServer 观察
    observability::Logger *logger_;                   // 可选日志借用
    observability::QueryCounters &metrics_;           // 查询统计收集器
    std::unique_ptr<service::RoutedSearchTask> task_; // 独占请求载荷
};

/**
 * 连接核心提交拥有请求的接口；所有拒绝都保持 source 不变。
 */
class RoutedRequestSubmitter {
public:
    virtual ~RoutedRequestSubmitter() noexcept = default;

    [[nodiscard]] virtual concurrency::TaskSubmitResult try_submit(
        std::unique_ptr<service::RoutedSearchTask> &source) = 0;
};

/**
 * 把 RoutedSearchTask 包装成 SearchJob 并提交给固定 WorkerPool。
 * 不拥有服务、线程池、结果队列或 eventfd；绑定对象须覆盖最后提交调用。
 */
class Submitter final : public RoutedRequestSubmitter {
public:
    Submitter(const service::SearchService &service,
        std::atomic<int> &error,
        observability::Logger *logger,
        observability::QueryCounters &metrics);

    Submitter(const Submitter &) = delete;
    Submitter &operator=(const Submitter &) = delete;
    ~Submitter() noexcept override = default;

    // 监听开放前绑定结果目标和线程池
    void bind(CompletionTarget target, concurrency::WorkerPool *pool) noexcept;

    // 池满、关闭或参数无效时拒绝并保持 source；accepted 才移走请求
    [[nodiscard]] concurrency::TaskSubmitResult try_submit(
        std::unique_ptr<service::RoutedSearchTask> &source) override;

private:
    const service::SearchService &service_;   // 服务借用
    std::atomic<int> &error_;                 // 发布失败首因
    observability::Logger *logger_;           // 可选日志借用
    observability::QueryCounters &metrics_;   // 查询统计
    CompletionTarget target_{nullptr, -1};    // 结果队列与 eventfd
    concurrency::WorkerPool *pool_ = nullptr; // 固定线程池借用
};

} // namespace finch::server

#endif // SEARCH_JOB_HPP
