/*
 * PROJECT : FINCH
 * FILE    : search_task.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 已准入的SEARCH/SUGGEST请求载荷实现 
 */

#include <finch/service/search_task.hpp>

#include <type_traits>
#include <utility>

namespace finch::service {

namespace {

static_assert(std::is_nothrow_move_constructible_v<protocol::Frame>);
static_assert(std::is_nothrow_move_assignable_v<protocol::Frame>);

// 把Frame标记为移空：关联号归零并清空Body
void invalidate(protocol::Frame &frame) noexcept {
    frame.request_id = 0;
    frame.body.clear();
}

} // namespace

SearchTask::SearchTask(protocol::Frame &&source, std::size_t limit) noexcept
    : request_(std::move(source)), body_limit_(limit) {
    invalidate(source);
}

std::variant<SearchTask, protocol::ProtocolError> SearchTask::create(
    protocol::Frame &source, std::size_t limit) {
    // 先按server角色完整准入；非法帧在这里返回codec的首因
    if (const auto error = protocol::validate_frame(source, protocol::ReceiveRole::server, limit)) {
        return *error;
    }
    // 只接受SEARCH/SUGGEST；合法的其他请求类型在准入之后才拒绝
    if (source.message_type != protocol::MessageType::search_request
        && source.message_type != protocol::MessageType::suggest_request) {
        return protocol::ProtocolError::message_type;
    }
    // 从这里起只剩不抛异常的移动，成功构造不会丢失拥有者
    return SearchTask(std::move(source), limit);
}

SearchTask::SearchTask(SearchTask &&other) noexcept
    : request_(std::move(other.request_)), body_limit_(std::exchange(other.body_limit_, 0)) {
    invalidate(other.request_);
}

SearchTask &SearchTask::operator=(SearchTask &&other) noexcept {
    if (this != &other) {
        request_ = std::move(other.request_);
        body_limit_ = std::exchange(other.body_limit_, 0);
        invalidate(other.request_);
    }
    return *this;
}

bool SearchTask::valid() const noexcept {
    return request_.request_id != 0;
}

const protocol::Frame *SearchTask::request() const & noexcept {
    return valid() ? &request_ : nullptr;
}

std::size_t SearchTask::body_limit() const noexcept {
    return body_limit_;
}

} // namespace finch::service
