/*
 * PROJECT : FINCH
 * FILE    : worker_pool.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 固定线程池 
 */

#ifndef WORKER_POOL_HPP
#define WORKER_POOL_HPP

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <finch/concurrency/task_queue.hpp>

namespace finch::concurrency {

/**
 * 独占的可执行任务基类；具体任务拥有自己的输入和依赖生命周期，execute可抛异常。
 */
class WorkerTask {
public:
    virtual ~WorkerTask() noexcept = default;
    // 由一个worker调用一次
    virtual void execute() = 0;

protected:
    WorkerTask() = default;
    WorkerTask(const WorkerTask &) = delete;
    WorkerTask &operator=(const WorkerTask &) = delete;
};

/**
 * 报告锁内的按值快照；统计到execute返回或抛出，不保证任务析构已完成。
 */
struct WorkerPoolReport {
    std::uint64_t succeeded = 0; // 成功执行数，饱和计数
    std::uint64_t failed = 0;    // execute抛出数，饱和计数；失败不停止其他任务
    std::uint64_t busy = 0;      // 正在执行任务的worker数，最大为线程数
};

/**
 * 固定线程数的一次性线程池；内部复用有界TaskQueue，关闭后排空已接收任务再退出。
 * 不可复制、不可移动、不可重启；worker不能join自己的池；析构自动join。
 */
class WorkerPool final {
public:
    /**
     * 启动workers个线程（1-64）和容量为capacity的任务队列；非法参数抛std::invalid_argument。
     */
    WorkerPool(std::size_t workers, std::size_t capacity);
    ~WorkerPool() noexcept;
    WorkerPool(const WorkerPool &) = delete;
    WorkerPool &operator=(const WorkerPool &) = delete;
    WorkerPool(WorkerPool &&) = delete;
    WorkerPool &operator=(WorkerPool &&) = delete;

    // 复用TaskQueue的提交合同；只有accepted移走源
    [[nodiscard]] TaskSubmitResult try_submit(std::unique_ptr<WorkerTask> &source);
    // 幂等关闭入口并唤醒worker
    void request_stop();
    // 先关闭再等待全部worker；重复或并发join串行且幂等；本池worker调用抛std::logic_error
    void join();
    // 队列同锁快照，不含执行中任务
    [[nodiscard]] TaskQueueStatus queue_status() const;
    // 统计与首异常的同锁快照
    [[nodiscard]] WorkerPoolReport report() const;

private:
    void worker_main() noexcept;
    void rollback_start() noexcept;

    TaskQueue<WorkerTask> queue_;             // 已接收但未取出的任务
    std::vector<std::thread> threads_;        // 构造者创建，join时回收
    std::mutex start_mutex_;                  // 保护ready_、start_、abort_
    std::condition_variable start_cv_;        // 全部就绪后统一放行；失败统一放行退出
    std::size_t ready_ = 0;                   // 已进入启动门禁的worker数，仅构造阶段写入
    bool start_ = false;                      // 单向放行开关，构造者设置
    bool abort_ = false;                      // 启动失败时退出，不消费任务
    std::mutex join_mutex_;                   // 串行化控制者join，不包围任务执行
    mutable std::mutex report_mutex_;         // 保护report_，不包围任务执行或析构
    WorkerPoolReport report_;                 // 统计与首个异常
    static thread_local WorkerPool *current_; // 当前线程所属的池，用于拒绝self-join
};

} // namespace finch::concurrency

#endif // WORKER_POOL_HPP
