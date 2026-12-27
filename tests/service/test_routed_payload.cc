/*
 * PROJECT : FINCH
 * FILE    : test_routed_payload.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 路由载荷测试 
 */

#include "../support/check.hpp"

#include <string>
#include <utility>
#include <variant>

#include <finch/service/routed_payload.hpp>

using namespace finch::protocol;
using namespace finch::service;
using finch::base::ConnectionId;

namespace {

SearchTask make_task(std::uint64_t id = 7) {
    Frame source{MessageType::search_request, 0, id, "{}"};
    auto result = SearchTask::create(source);
    CHECK(std::holds_alternative<SearchTask>(result));
    return std::get<SearchTask>(std::move(result));
}

} // namespace

int main() {
    // 1. 无效身份与空载荷拒绝，源保持不变
    {
        auto task = make_task();
        CHECK(std::get<RouteError>(RoutedSearchTask::create({}, task))
              == RouteError::invalid_identity);
        CHECK(task.valid());
        auto moved = std::move(task);
        CHECK(std::get<RouteError>(RoutedSearchTask::create({0, 0, 1}, task))
              == RouteError::empty_payload);
    }

    // 2. 成功包装：身份与请求一起移动，源被移空
    {
        auto task = make_task(42);
        auto result = RoutedSearchTask::create({0, 3, 9}, task);
        CHECK(std::holds_alternative<RoutedSearchTask>(result));
        auto routed = std::get<RoutedSearchTask>(std::move(result));
        CHECK(!task.valid());
        CHECK(routed.valid());
        CHECK(routed.route() == (ConnectionId{0, 3, 9}));
        CHECK(routed.payload()->request()->request_id == 42);

        auto completion = RoutedCompletion::success(routed, "{\"ok\":true}");
        CHECK(std::holds_alternative<RoutedCompletion>(completion));
        auto routed_completion = std::get<RoutedCompletion>(std::move(completion));
        CHECK(routed_completion.valid());
        CHECK(routed_completion.route() == (ConnectionId{0, 3, 9}));
        CHECK(routed_completion.payload()->frame()->request_id == 42);
        CHECK(routed_completion.payload()->frame()->body == "{\"ok\":true}");

        auto error = RoutedCompletion::error(routed, ErrorStatus::resource_limit);
        CHECK(std::holds_alternative<RoutedCompletion>(error));
        auto routed_error = std::get<RoutedCompletion>(std::move(error));
        CHECK(routed_error.payload()->frame()->status == 6);

        auto moved_completion = std::move(routed_completion);
        CHECK(!routed_completion.valid());
        CHECK(routed_completion.route() == ConnectionId{});
        CHECK(moved_completion.valid());

        auto moved_task = std::move(routed);
        CHECK(!routed.valid());
        CHECK(routed.route() == ConnectionId{});
        CHECK(moved_task.valid());
    }

    // 3. 移空任务不能生成结果
    {
        auto task = make_task();
        auto result = RoutedSearchTask::create({0, 0, 1}, task);
        auto routed = std::get<RoutedSearchTask>(std::move(result));
        auto moved = std::move(routed);
        CHECK(std::get<RouteError>(RoutedCompletion::success(routed, "{}"))
              == RouteError::empty_payload);
        CHECK(std::get<RouteError>(RoutedCompletion::error(routed, ErrorStatus::internal_error))
              == RouteError::empty_payload);
    }

    std::cout << "ok\n";
    return 0;
}
