/*
 * PROJECT : FINCH
 * FILE    : deadline_queue.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 固定容量期限集合
 */

#ifndef DEADLINE_QUEUE_HPP
#define DEADLINE_QUEUE_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace finch::io {

// CLOCK_MONOTONIC 自其纪元起的纳秒
using DeadlineTime = std::int64_t;

/**
 * 纯值期限条目，不拥有连接或回调；key 不证明连接身份仍然存活。
 */
struct DeadlineEntry final {
    std::uint64_t key = 0; // 调用方分配的非零不透明 key
    DeadlineTime when = 0; // 正的 CLOCK_MONOTONIC 绝对纳秒，等于当前时间即到期
};

/**
 * 插入或更新期限的结果。
 */
enum class DeadlineUpdate {
    stored,  // 已插入或原位替换
    full,    // 新 key 无空位
    invalid  // key 为 0 或时间非正
};

/**
 * 所属 I/O 线程串行操作的固定容量期限集合。
 * 不读时钟、不加锁、不执行回调，预分配后操作不分配且不抛异常。
 */
class DeadlineQueue final {
public:
    // 容量须在 [1,65536]，否则抛 std::invalid_argument
    explicit DeadlineQueue(std::size_t capacity);
    ~DeadlineQueue() noexcept = default;
    DeadlineQueue(const DeadlineQueue &) = delete;
    DeadlineQueue &operator=(const DeadlineQueue &) = delete;
    DeadlineQueue(DeadlineQueue &&) = delete;
    DeadlineQueue &operator=(DeadlineQueue &&) = delete;

    // 同 key 原位替换；新 key 仅在存在空位时插入
    [[nodiscard]] DeadlineUpdate upsert(DeadlineEntry entry) noexcept;

    // 精确删除 key；存在返回 true
    [[nodiscard]] bool erase(std::uint64_t key) noexcept;

    // 返回最小 (when,key) 期限，空集合返回 nullopt
    [[nodiscard]] std::optional<DeadlineEntry> next() const noexcept;

    // 最早期限不晚于 now 时删除并返回，否则保持集合不变
    [[nodiscard]] std::optional<DeadlineEntry> pop_due(DeadlineTime now) noexcept;

    // 当前真实条目数，不含任何旧副本
    [[nodiscard]] std::size_t size() const noexcept {
        return size_;
    }

    // 构造时冻结的条目上限，不代表 fd、RSS 或全局请求预算
    [[nodiscard]] std::size_t capacity() const noexcept {
        return entries_.size();
    }

private:
    std::vector<DeadlineEntry> entries_; // 固定长度存储，只有 [0,size_) 为活跃条目
    std::size_t size_ = 0;               // 活跃条目数，不扩容
};

} // namespace finch::io

#endif // DEADLINE_QUEUE_HPP
