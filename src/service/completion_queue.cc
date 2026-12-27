/*
 * PROJECT : FINCH
 * FILE    : completion_queue.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 有界完成结果队列实现 
 */

#include <finch/service/completion_queue.hpp>

#include <stdexcept>
#include <utility>

namespace finch::service {
namespace {

// 校验队列容量范围
std::size_t checked_capacity(std::size_t capacity) {
    if (capacity == 0 || capacity > 65536) {
        throw std::invalid_argument("invalid completion queue capacity");
    }
    return capacity;
}

} // namespace

CompletionQueue::CompletionQueue(std::uint32_t reactor_id, std::size_t capacity)
    : reactor_id_(reactor_id), slots_(checked_capacity(capacity)) {}

CompletionPublishResult CompletionQueue::try_publish(std::unique_ptr<RoutedCompletion> &source) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (closed_) {
        return CompletionPublishResult::closed;
    }
    if (!source || !source->valid()) {
        return CompletionPublishResult::invalid_completion;
    }
    if (source->route().reactor_id != reactor_id_) {
        return CompletionPublishResult::wrong_reactor;
    }
    if (size_ == slots_.size()) {
        return CompletionPublishResult::full;
    }
    // 活跃环区之外为空；计算距环尾距离避免 head_ + size_ 溢出
    const auto gap = slots_.size() - head_;
    const auto tail = size_ >= gap ? size_ - gap : head_ + size_;
    slots_[tail] = std::move(source);
    ++size_;
    return CompletionPublishResult::accepted;
}

std::unique_ptr<RoutedCompletion> CompletionQueue::try_pop() {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (size_ == 0) {
        return {};
    }
    auto output = std::move(slots_[head_]);
    ++head_;
    if (head_ == slots_.size()) {
        head_ = 0;
    }
    --size_;
    return output;
}

void CompletionQueue::close() {
    const std::lock_guard<std::mutex> lock(mutex_);
    closed_ = true;
}

CompletionQueueStatus CompletionQueue::status() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return {reactor_id_, slots_.size(), size_, closed_};
}

} // namespace finch::service
