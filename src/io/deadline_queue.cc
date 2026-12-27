/*
 * PROJECT : FINCH
 * FILE    : deadline_queue.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 固定容量期限集合实现
 */

#include <finch/io/deadline_queue.hpp>

#include <stdexcept>

namespace finch::io {

namespace {

// 校验期限队列容量
std::size_t checked_capacity(std::size_t capacity) {
    if (capacity == 0 || capacity > 65536) {
        throw std::invalid_argument{"invalid deadline queue capacity"};
    }
    return capacity;
}

// 比较两个期限，先比时间再比 key，保证同刻顺序稳定
bool earlier(DeadlineEntry left, DeadlineEntry right) noexcept {
    return left.when < right.when
           || (left.when == right.when && left.key < right.key);
}

} // namespace

DeadlineQueue::DeadlineQueue(std::size_t capacity) : entries_(checked_capacity(capacity)) {}

DeadlineUpdate DeadlineQueue::upsert(DeadlineEntry entry) noexcept {
    if (entry.key == 0 || entry.when <= 0) {
        return DeadlineUpdate::invalid;
    }
    for (std::size_t i = 0; i < size_; ++i) {
        if (entries_[i].key == entry.key) {
            entries_[i] = entry;
            return DeadlineUpdate::stored;
        }
    }
    if (size_ == entries_.size()) {
        return DeadlineUpdate::full;
    }
    entries_[size_++] = entry;
    return DeadlineUpdate::stored;
}

bool DeadlineQueue::erase(std::uint64_t key) noexcept {
    for (std::size_t i = 0; i < size_; ++i) {
        if (entries_[i].key == key) {
            entries_[i] = entries_[--size_];
            return true;
        }
    }
    return false;
}

std::optional<DeadlineEntry> DeadlineQueue::next() const noexcept {
    if (size_ == 0) {
        return std::nullopt;
    }
    auto result = entries_[0];
    for (std::size_t i = 1; i < size_; ++i) {
        if (earlier(entries_[i], result)) {
            result = entries_[i];
        }
    }
    return result;
}

std::optional<DeadlineEntry> DeadlineQueue::pop_due(DeadlineTime now) noexcept {
    const auto result = next();
    if (!result || result->when > now) {
        return std::nullopt;
    }
    (void)erase(result->key);
    return result;
}

} // namespace finch::io
