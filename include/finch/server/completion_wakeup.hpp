/*
 * PROJECT : FINCH
 * FILE    : completion_wakeup.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 结果入队与eventfd通知
 */

#ifndef COMPLETION_WAKEUP_HPP
#define COMPLETION_WAKEUP_HPP

#include <memory>
#include <system_error>

#include <finch/service/completion_queue.hpp>

namespace finch::server {

/**
 * 所属 Reactor 的稳定结果目标和 eventfd 借用。
 */
struct CompletionTarget final {
    service::CompletionQueue *queue = nullptr; // 结果队列，调用期间保持存活
    int wakeup_fd = -1;                        // 非阻塞普通 eventfd
};

/**
 * 入队与通知的分步结果；通知失败不回滚已入队结果。
 */
struct CompletionWakeupResult final {
    service::CompletionPublishResult publish = service::CompletionPublishResult::invalid_completion;
    std::error_code notification_error{}; // 仅 accepted 时尝试通知
};

/**
 * 先向队列提交独占结果，再在队列锁外通知 eventfd。
 */
[[nodiscard]] CompletionWakeupResult try_publish_and_notify(service::CompletionQueue &queue,
    std::unique_ptr<service::RoutedCompletion> &source,
    int stable_wakeup_fd);

} // namespace finch::server

#endif // COMPLETION_WAKEUP_HPP
