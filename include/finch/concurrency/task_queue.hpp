/*
 * PROJECT : FINCH
 * FILE    : task_queue.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 有界多生产者/多消费者任务队列
 */

#ifndef TASK_QUEUE_HPP
#define TASK_QUEUE_HPP

#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace finch::concurrency {

/**
 * 提交结论；只有accepted会移走源。
 */
enum class TaskSubmitResult {
    accepted,     // 已入队，源被移走
    closed,       // 提交入口已关闭
    invalid_task, // 源为空
    full          // 队列已满
};

/**
 * 同一锁内的按值快照，不预留容量，不证明外部调用者已经静止。
 */
struct TaskQueueStatus {
    std::size_t capacity; // 构造时固定的正条目上限，不限制任务字节或执行中任务
    std::size_t size;     // 尚未取出的条目数
    bool closed;          // 提交入口是否已关闭
};

/**
 * 多生产者/多消费者的固定容量FIFO，只交接独占任务，不创建线程、不执行任务。
 */
template <class T>
class TaskQueue final {
    static_assert(std::is_nothrow_destructible_v<T>, "task destruction must not throw");

public:
    /**
     * 校验正容量后一次性预分配空槽；容量为0抛std::invalid_argument。
     */
    explicit TaskQueue(std::size_t capacity) {
        if (capacity == 0) {
            throw std::invalid_argument{"task queue capacity must be positive"};
        }
        slots_.resize(capacity);
    }

    ~TaskQueue() noexcept = default;
    TaskQueue(const TaskQueue &) = delete;
    TaskQueue &operator=(const TaskQueue &) = delete;
    TaskQueue(TaskQueue &&) = delete;
    TaskQueue &operator=(TaskQueue &&) = delete;

    /**
     * 尝试提交一个拥有者，不等待容量；仅accepted时移走源。
     */
    [[nodiscard]] TaskSubmitResult try_submit(std::unique_ptr<T> &source) {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (closed_) {
                return TaskSubmitResult::closed;
            }
            if (!source) {
                return TaskSubmitResult::invalid_task;
            }
            if (size_ == slots_.size()) {
                return TaskSubmitResult::full;
            }
            // 活跃环区之外必为空；用距环尾的距离计算tail，避免head_ + size_溢出
            const auto gap = slots_.size() - head_;
            const auto tail = size_ >= gap ? size_ - gap : head_ + size_;
            slots_[tail] = std::move(source);
            ++size_;
        }
        available_.notify_one();
        return TaskSubmitResult::accepted;
    }

    /**
     * 非阻塞取出最早任务；开放或关闭的空队列都返回空指针。
     */
    [[nodiscard]] std::unique_ptr<T> try_pop() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return pop_locked();
    }

    /**
     * 等待有任务或关闭；关闭后仍按FIFO排空，只有关闭且为空时返回空指针。
     */
    [[nodiscard]] std::unique_ptr<T> wait_pop() {
        std::unique_lock<std::mutex> lock(mutex_);
        available_.wait(lock, [this] {
            return size_ != 0 || closed_;
        });
        return pop_locked();
    }

    /**
     * 幂等关闭提交入口，不清空已有任务，唤醒所有等待消费者。
     */
    void close() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        available_.notify_all();
    }

    /**
     * 加锁复制当前状态。
     */
    [[nodiscard]] TaskQueueStatus status() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return {slots_.size(), size_, closed_};
    }

private:
    // 调用者持锁；移动后原槽为空，锁内不会析构用户任务
    std::unique_ptr<T> pop_locked() noexcept {
        if (size_ == 0) {
            return {};
        }
        auto task = std::move(slots_[head_]);
        ++head_;
        if (head_ == slots_.size()) {
            head_ = 0;
        }
        --size_;
        return task;
    }

    std::vector<std::unique_ptr<T>> slots_; // 固定空槽，活跃环区各占一个非空任务
    mutable std::mutex mutex_;              // 保护槽位、head_、size_、closed_并发布任务可见性
    std::condition_variable available_;     // 只提示检查谓词，通知次数不等于任务数
    std::size_t head_ = 0;                  // 下一次取出位置，始终小于容量
    std::size_t size_ = 0;                  // 队列内条目数，已取出的任务不计入
    bool closed_ = false;                   // 不可重开；与提交在同一个锁内排序
};

} // namespace finch::concurrency

#endif // TASK_QUEUE_HPP
