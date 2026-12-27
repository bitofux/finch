/*
 * PROJECT : FINCH
 * FILE    : completion.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 拥有型载荷实现 
 */

#include <finch/service/completion.hpp>

#include <utility>

namespace finch::service {

namespace {

// 把Frame标记为移空：关联号归零并清空Body
void invalidate(protocol::Frame &frame) noexcept {
    frame.request_id = 0;
    frame.body.clear();
}

} // namespace

Completion::Completion(protocol::Frame &&frame) noexcept : frame_(std::move(frame)) {
    invalidate(frame);
}

std::variant<Completion, protocol::ProtocolError> Completion::success(
    const SearchTask &task, std::string_view body) {
    // 移空任务直接拒绝，先于任何Body检查
    if (!task.valid()) {
        return protocol::ProtocolError::request_id;
    }
    auto result = protocol::make_response(*task.request(), body, task.body_limit());
    if (const auto *error = std::get_if<protocol::ProtocolError>(&result)) {
        return *error;
    }
    return Completion(std::move(std::get<protocol::Frame>(result)));
}

std::variant<Completion, protocol::ProtocolError> Completion::error(
    const SearchTask &task, protocol::ErrorStatus status) {
    if (!task.valid()) {
        return protocol::ProtocolError::request_id;
    }
    auto result = protocol::make_error_response(*task.request(), status, task.body_limit());
    if (const auto *error = std::get_if<protocol::ProtocolError>(&result)) {
        return *error;
    }
    return Completion(std::move(std::get<protocol::Frame>(result)));
}

Completion::Completion(Completion &&other) noexcept : frame_(std::move(other.frame_)) {
    invalidate(other.frame_);
}

Completion &Completion::operator=(Completion &&other) noexcept {
    if (this != &other) {
        frame_ = std::move(other.frame_);
        invalidate(other.frame_);
    }
    return *this;
}

bool Completion::valid() const noexcept {
    return frame_.request_id != 0;
}

const protocol::Frame *Completion::frame() const & noexcept {
    return valid() ? &frame_ : nullptr;
}

protocol::Frame Completion::take_frame() && noexcept {
    auto result = std::move(frame_);
    invalidate(frame_);
    return result;
}

} // namespace finch::service
