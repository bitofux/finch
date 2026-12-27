/*
 * PROJECT : FINCH
 * FILE    : test_completion.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <string>
#include <utility>
#include <variant>

#include <finch/service/completion.hpp>

using namespace finch::protocol;
using namespace finch::service;

namespace {

SearchTask make_task(MessageType type, std::uint64_t id, std::size_t limit = frame_max_body_bytes) {
    Frame source{type, 0, id, "{}"};
    auto result = SearchTask::create(source, limit);
    return std::get<SearchTask>(std::move(result));
}

} // namespace

int main() {
    // 1. 成功响应：映射类型、原值回传关联号、拥有独立Body
    for (auto type : {MessageType::search_request, MessageType::suggest_request}) {
        auto task = make_task(type, 42, 128);
        std::string body = "{\"items\":[]}";
        auto result = Completion::success(task, body);
        auto completion = std::get<Completion>(std::move(result));
        body.assign(4096, 'x'); // 输入字符串随后变化，不影响响应
        CHECK(completion.valid());
        CHECK(completion.frame()->message_type
              == (type == MessageType::search_request ? MessageType::search_response
                                                      : MessageType::suggest_response));
        CHECK(completion.frame()->status == 0);
        CHECK(completion.frame()->request_id == 42);
        CHECK(completion.frame()->body == "{\"items\":[]}");
        CHECK(!validate_frame(*completion.frame(), ReceiveRole::client, 128));
    }

    // 2. 错误响应：六种状态固定诊断；移空任务优先报request_id
    {
        auto task = make_task(MessageType::search_request, 7, 256);
        for (unsigned int code = 1; code <= 6; ++code) {
            auto result = Completion::error(task, static_cast<ErrorStatus>(code));
            const auto &completion = std::get<Completion>(result);
            CHECK(completion.frame()->message_type == MessageType::error_response);
            CHECK(completion.frame()->status == code);
            CHECK(completion.frame()->request_id == 7);
            CHECK(!validate_frame(*completion.frame(), ReceiveRole::client, 256));
        }
        CHECK(std::get<ProtocolError>(Completion::error(task, static_cast<ErrorStatus>(9)))
              == ProtocolError::status);
        auto moved = std::move(task);
        CHECK(!task.valid());
        CHECK(
            std::get<ProtocolError>(Completion::success(task, "{}")) == ProtocolError::request_id);
        CHECK(std::get<ProtocolError>(Completion::error(task, ErrorStatus::internal_error))
              == ProtocolError::request_id);
    }

    // 3. 响应沿用task的本地预算；错误Body超限不递归
    {
        auto task = make_task(MessageType::search_request, 3, 2);
        CHECK(std::get<ProtocolError>(Completion::success(task, "{ }"))
              == ProtocolError::body_length);
        CHECK(std::get<ProtocolError>(Completion::error(task, ErrorStatus::internal_error))
              == ProtocolError::body_length);
        CHECK(std::get<Completion>(Completion::success(task, "{}")).valid()); // 无命中也可成功
    }

    // 4. 移动、自移动与take_frame
    {
        auto task = make_task(MessageType::search_request, 9);
        auto result = Completion::success(task, "{}");
        auto completion = std::get<Completion>(std::move(result));
        auto moved = std::move(completion);
        CHECK(!completion.valid() && completion.frame() == nullptr);
        CHECK(moved.valid() && moved.frame()->request_id == 9);
        auto &self = moved;
        moved = std::move(self);
        CHECK(moved.valid());
        auto frame = std::move(moved).take_frame();
        CHECK(frame.request_id == 9 && frame.body == "{}");
        CHECK(!moved.valid());
        auto empty = std::move(moved).take_frame(); // 重复取出返回无效Frame
        CHECK(empty.request_id == 0 && empty.body.empty());
    }

    std::cout << "ok\n";
    return 0;
}
