/*
 * PROJECT : FINCH
 * FILE    : test_completion_queue.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 完成结果队列测试 
 */

#include "../support/check.hpp"

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

#include <finch/service/completion_queue.hpp>

using namespace finch::protocol;
using namespace finch::service;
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
    // 1. 容量校验
    {
        bool threw = false;
        try {
            CompletionQueue queue(0, 0);
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        CHECK(threw);
    }

    CompletionQueue queue(7, 2);

    // 2. FIFO 发布与取出
    auto first = make_completion({7, 0, 1}, 11);
    auto second = make_completion({7, 1, 1}, 12);
    CHECK(queue.try_publish(first) == CompletionPublishResult::accepted);
    CHECK(!first);
    CHECK(queue.try_publish(second) == CompletionPublishResult::accepted);
    CHECK(queue.status().size == 2);

    auto out1 = queue.try_pop();
    auto out2 = queue.try_pop();
    CHECK(out1 && out1->payload()->frame()->request_id == 11);
    CHECK(out2 && out2->payload()->frame()->request_id == 12);
    CHECK(!queue.try_pop());

    // 3. 拒绝顺序：无效、错误 Reactor、满，均保持源
    std::unique_ptr<RoutedCompletion> empty;
    CHECK(queue.try_publish(empty) == CompletionPublishResult::invalid_completion);

    auto wrong = make_completion({8, 0, 1}, 13);
    CHECK(queue.try_publish(wrong) == CompletionPublishResult::wrong_reactor);
    CHECK(wrong && wrong->valid());

    auto full1 = make_completion({7, 0, 1}, 14);
    auto full2 = make_completion({7, 1, 1}, 15);
    auto full3 = make_completion({7, 0, 1}, 17);
    CHECK(queue.try_publish(full1) == CompletionPublishResult::accepted);
    CHECK(queue.try_publish(full2) == CompletionPublishResult::accepted);
    CHECK(queue.try_publish(full3) == CompletionPublishResult::full);
    CHECK(full3 && full3->valid());

    // 4. close 拒绝发布但保留已有条目可取出
    queue.close();
    auto closed_source = make_completion({7, 0, 1}, 16);
    CHECK(queue.try_publish(closed_source) == CompletionPublishResult::closed);
    CHECK(closed_source && closed_source->valid());
    CHECK(queue.status().closed);
    auto remaining = queue.try_pop();
    CHECK(remaining && remaining->payload()->frame()->request_id == 14);
    auto remaining2 = queue.try_pop();
    CHECK(remaining2 && remaining2->payload()->frame()->request_id == 15);
    CHECK(!queue.try_pop());

    std::cout << "ok\n";
    return 0;
}
