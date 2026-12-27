/*
 * PROJECT : FINCH
 * FILE    : completion_queue.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 有界完成结果队列
 */

#ifndef COMPLETION_QUEUE_HPP
#define COMPLETION_QUEUE_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include <finch/service/routed_payload.hpp>

namespace finch::service {

/**
 * 结果发布结论；所有拒绝都保持源不变。
 */
enum class CompletionPublishResult {
    accepted,           // 已入队，源被移走
    closed,             // 发布入口已关闭
    invalid_completion, // 源为空或结果无效
    wrong_reactor,      // 结果不属于本队列的 Reactor
    full                // 队列已满
};

/**
 * 同锁复制的队列状态。
 */
struct CompletionQueueStatus final {
    std::uint32_t reactor_id; // 构造时冻结的所属 Reactor
    std::size_t capacity;     // 固定条目容量
    std::size_t size;         // 尚未取出的结果数，陈旧结果也计入
    bool closed;              // 发布入口是否已关闭
};

/**
 * 固定一个 Reactor 目的地的有界 FIFO 结果邮箱。
 * 发布和取出由同一互斥量保护；不创建线程，不通知 eventfd。
 */
class CompletionQueue final {
public:
    // 容量须在 [1, 65536]，否则抛 std::invalid_argument
    CompletionQueue(std::uint32_t reactor_id, std::size_t capacity);
    ~CompletionQueue() noexcept = default;
    CompletionQueue(const CompletionQueue &) = delete;
    CompletionQueue &operator=(const CompletionQueue &) = delete;
    CompletionQueue(CompletionQueue &&) = delete;
    CompletionQueue &operator=(CompletionQueue &&) = delete;

    // 按 closed → invalid_completion → wrong_reactor → full 顺序检查，成功才移动源
    [[nodiscard]] CompletionPublishResult try_publish(std::unique_ptr<RoutedCompletion> &source);

    // 非阻塞取出最早结果；空队列返回空指针
    [[nodiscard]] std::unique_ptr<RoutedCompletion> try_pop();

    // 幂等关闭发布入口，保留已入队结果
    void close();

    // 同锁复制当前状态
    [[nodiscard]] CompletionQueueStatus status() const;

private:
    const std::uint32_t reactor_id_;                       // 固定目的 Reactor 编号
    std::vector<std::unique_ptr<RoutedCompletion>> slots_; // 固定空槽，环区存放结果
    mutable std::mutex mutex_;                             // 保护槽位、head_、size_、closed_
    std::size_t head_ = 0;                                 // 下一次取出位置
    std::size_t size_ = 0;                                 // 当前结果数
    bool closed_ = false;                                  // 不可重开
};

} // namespace finch::service

#endif // COMPLETION_QUEUE_HPP
