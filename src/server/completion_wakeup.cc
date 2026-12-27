/*
 * PROJECT : FINCH
 * FILE    : completion_wakeup.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 结果入队与eventfd通知实现 
 */

#include <finch/server/completion_wakeup.hpp>

#include <finch/io/eventfd_wakeup.hpp>

namespace finch::server {

CompletionWakeupResult try_publish_and_notify(service::CompletionQueue &queue,
    std::unique_ptr<service::RoutedCompletion> &source,
    int stable_wakeup_fd) {
    const auto result = queue.try_publish(source);
    // 队列锁已释放；消费者可先于通知取出，通知失败不回滚已提交结果
    return {result,
        result == service::CompletionPublishResult::accepted ? io::notify_eventfd(stable_wakeup_fd)
                                                             : std::error_code{}};
}

} // namespace finch::server
