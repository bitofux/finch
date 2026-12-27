/*
 * PROJECT : FINCH
 * FILE    : test_search_task.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 请求载荷测试 
 */

#include "../support/check.hpp"

#include <stdexcept>
#include <string>
#include <utility>
#include <variant>

#include <finch/service/search_task.hpp>

using namespace finch::protocol;
using namespace finch::service;

int main() {
    // 1. 合法SEARCH/SUGGEST：成功才移走源，保留原始Body与预算
    for (auto type : {MessageType::search_request, MessageType::suggest_request}) {
        Frame source{type, 0, 42, "{\"query\":\"中文\"}"};
        auto result = SearchTask::create(source, 64);
        CHECK(std::holds_alternative<SearchTask>(result));
        auto task = std::get<SearchTask>(std::move(result));
        CHECK(source.request_id == 0 && source.body.empty()); // 源被移空
        CHECK(task.valid());
        CHECK(task.body_limit() == 64);
        CHECK(task.request()->message_type == type);
        CHECK(task.request()->request_id == 42);
        CHECK(task.request()->body == "{\"query\":\"中文\"}");
    }

    // 2. 拒绝保留源：非法帧先报codec原因，合法非SEARCH/SUGGEST报message_type
    {
        Frame ping{MessageType::ping, 0, 7, "{}"};
        const auto before = ping;
        const auto r1 = SearchTask::create(ping);
        CHECK(std::get<ProtocolError>(r1) == ProtocolError::message_type);
        CHECK(ping.request_id == before.request_id && ping.body == before.body);
        Frame bad{MessageType::search_request, 0, 7, "[]"};
        const auto r2 = SearchTask::create(bad);
        CHECK(std::get<ProtocolError>(r2) == ProtocolError::json_object);
    }

    // 3. 移动与移空；自移动保持
    {
        Frame source{MessageType::search_request, 0, 9, "{}"};
        auto result = SearchTask::create(source);
        auto task = std::get<SearchTask>(std::move(result));
        auto moved = std::move(task);
        CHECK(!task.valid() && task.request() == nullptr && task.body_limit() == 0);
        CHECK(moved.valid() && moved.request() != nullptr);
        auto &self = moved;
        moved = std::move(self);
        CHECK(moved.valid() && moved.body_limit() == frame_max_body_bytes);
    }

    // 4. 非法预算抛异常且不改变源
    {
        Frame source{MessageType::search_request, 0, 1, "{}"};
        bool threw = false;
        try {
            (void)SearchTask::create(source, 1);
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        CHECK(threw && source.request_id == 1);
    }

    std::cout << "ok\n";
    return 0;
}
