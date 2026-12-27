/*
 * PROJECT : FINCH
 * FILE    : test_completion_wakeup.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 结果入队与eventfd通知测试 
 */

#include "../support/check.hpp"

#include <memory>
#include <utility>
#include <variant>

#include <finch/io/eventfd_wakeup.hpp>
#include <finch/server/completion_wakeup.hpp>

using namespace finch::protocol;
using namespace finch::service;
using namespace finch::server;
using finch::base::ConnectionId;

namespace {

std::unique_ptr<RoutedCompletion> make_completion(ConnectionId route, std::uint64_t id) {
    Frame source{MessageType::search_request, 0, id, "{}"};
    auto task_result = SearchTask::create(source);
    CHECK(std::holds_alternative<SearchTask>(task_result));
    auto task = std::get<SearchTask>(std::move(task_result));
    auto routed_result = RoutedSearchTask::create(route, task);
    CHECK(std::holds_alternative<RoutedSearchTask>(routed_result));
    auto routed = std::get<RoutedSearchTask>(std::move(routed_result));
    auto result = RoutedCompletion::success(routed, "{\"ok\":true}");
    CHECK(std::holds_alternative<RoutedCompletion>(result));
    return std::make_unique<RoutedCompletion>(std::get<RoutedCompletion>(std::move(result)));
}

} // namespace

int main() {
    auto created = finch::io::create_eventfd_wakeup();
    CHECK(std::holds_alternative<finch::io::UniqueFd>(created));
    auto fd = std::move(std::get<finch::io::UniqueFd>(created));

    CompletionQueue queue(7, 1);

    // 1. accepted 后通知 eventfd
    auto source = make_completion({7, 0, 1}, 21);
    const auto accepted = try_publish_and_notify(queue, source, fd.get());
    CHECK(accepted.publish == CompletionPublishResult::accepted);
    CHECK(!accepted.notification_error);
    CHECK(!source);
    const auto drained = finch::io::drain_eventfd(fd.get());
    CHECK(drained.state == finch::io::EventFdDrainState::drained);
    CHECK(drained.successful_reads >= 1);

    // 2. 队列满时拒绝且不通知 eventfd
    auto held = make_completion({7, 0, 1}, 22);
    auto rejected = make_completion({7, 0, 1}, 23);
    CHECK(queue.try_publish(held) == CompletionPublishResult::full);
    CHECK(held && held->valid());
    const auto full = try_publish_and_notify(queue, rejected, fd.get());
    CHECK(full.publish == CompletionPublishResult::full);
    CHECK(!full.notification_error);
    CHECK(rejected && rejected->valid());
    const auto quiet = finch::io::drain_eventfd(fd.get());
    CHECK(quiet.state == finch::io::EventFdDrainState::drained);
    CHECK(quiet.successful_reads == 0);

    std::cout << "ok\n";
    return 0;
}
