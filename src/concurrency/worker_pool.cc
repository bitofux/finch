/*
 * PROJECT : FINCH
 * FILE    : worker_pool.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 固定线程池实现 
 */

#include <finch/concurrency/worker_pool.hpp>

#include <exception>
#include <limits>
#include <stdexcept>

namespace finch::concurrency {

namespace {

std::size_t checked_workers(std::size_t workers, std::size_t capacity) {
    if (workers == 0 || workers > 64) {
        throw std::invalid_argument{"worker count must be in [1, 64]"};
    }
    return capacity;
}

// 饱和计数，达到上限后不再增加
void increment(std::uint64_t &value) noexcept {
    if (value != std::numeric_limits<std::uint64_t>::max()) {
        ++value;
    }
}

} // namespace

thread_local WorkerPool *WorkerPool::current_ = nullptr;

WorkerPool::WorkerPool(std::size_t workers, std::size_t capacity)
    : queue_(checked_workers(workers, capacity)) {
    try {
        threads_.reserve(workers);
        for (std::size_t i = 0; i < workers; ++i) {
            threads_.emplace_back([this] {
                worker_main();
            });
        }
        // 等所有线程进入门禁后一次放行；创建中途失败在catch里回收已创建线程
        {
            std::unique_lock<std::mutex> lock(start_mutex_);
            start_cv_.wait(lock, [this, workers] {
                return ready_ == workers;
            });
            start_ = true;
        }
        start_cv_.notify_all();
    } catch (...) {
        rollback_start();
        throw;
    }
}

void WorkerPool::rollback_start() noexcept {
    try {
        {
            const std::lock_guard<std::mutex> lock(start_mutex_);
            abort_ = true;
            start_ = true;
        }
        start_cv_.notify_all();
        for (auto &thread : threads_) {
            thread.join();
        }
    } catch (...) {
        std::terminate();
    }
}

WorkerPool::~WorkerPool() noexcept {
    try {
        join();
    } catch (...) {
        std::terminate();
    }
}

TaskSubmitResult WorkerPool::try_submit(std::unique_ptr<WorkerTask> &source) {
    return queue_.try_submit(source);
}

void WorkerPool::request_stop() {
    queue_.close();
}

void WorkerPool::join() {
    // 必须在join锁前检查，避免控制者持锁等worker、worker反向等锁
    if (current_ == this) {
        throw std::logic_error{"worker cannot join its own pool"};
    }
    const std::lock_guard<std::mutex> lock(join_mutex_);
    request_stop();
    for (auto &thread : threads_) {
        if (thread.joinable()) {
            thread.join();
        }
    }
}

TaskQueueStatus WorkerPool::queue_status() const {
    return queue_.status();
}

WorkerPoolReport WorkerPool::report() const {
    const std::lock_guard<std::mutex> lock(report_mutex_);
    return report_;
}

void WorkerPool::worker_main() noexcept {
    try {
        // 启动门禁：所有worker就绪后才允许取任务
        {
            std::unique_lock<std::mutex> lock(start_mutex_);
            ++ready_;
            start_cv_.notify_all();
            start_cv_.wait(lock, [this] {
                return start_;
            });
            if (abort_) {
                return;
            }
        }
        current_ = this;
        while (auto task = queue_.wait_pop()) {
            {
                const std::lock_guard<std::mutex> lock(report_mutex_);
                ++report_.busy; // 执行前发布busy，不持报告锁执行任务
            }
            std::exception_ptr failure;
            try {
                task->execute();
            } catch (...) {
                failure = std::current_exception();
            }
            {
                const std::lock_guard<std::mutex> lock(report_mutex_);
                --report_.busy;
                if (failure) {
                    increment(report_.failed);
                } else {
                    increment(report_.succeeded);
                }
            }
            // task与failure在锁外销毁；异常不让worker停止消费
        }
        current_ = nullptr;
    } catch (...) {
        // 走到这里只可能是池自身同步设施失效，不可恢复
        std::terminate();
    }
}

} // namespace finch::concurrency
