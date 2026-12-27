/*
 * PROJECT : FINCH
 * FILE    : routed_payload.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 带连接身份的请求与结果载荷实现 
 */
#include <finch/service/routed_payload.hpp>

#include <utility>

namespace finch::service {

RoutedSearchTask::RoutedSearchTask(base::ConnectionId route, SearchTask &&source) noexcept
    : route_(route), payload_(std::move(source)) {}

std::variant<RoutedSearchTask, RouteError> RoutedSearchTask::create(
    base::ConnectionId route, SearchTask &source) noexcept {
    if (!route.valid()) {
        return RouteError::invalid_identity;
    }
    if (!source.valid()) {
        return RouteError::empty_payload;
    }
    return RoutedSearchTask(route, std::move(source));
}

RoutedSearchTask::RoutedSearchTask(RoutedSearchTask &&other) noexcept
    : route_(std::exchange(other.route_, {})), payload_(std::move(other.payload_)) {}

RoutedSearchTask &RoutedSearchTask::operator=(RoutedSearchTask &&other) noexcept {
    if (this != &other) {
        payload_ = std::move(other.payload_);
        route_ = std::exchange(other.route_, {});
    }
    return *this;
}

bool RoutedSearchTask::valid() const noexcept {
    return route_.valid() && payload_.valid();
}

base::ConnectionId RoutedSearchTask::route() const noexcept {
    return route_;
}

const SearchTask *RoutedSearchTask::payload() const & noexcept {
    return valid() ? &payload_ : nullptr;
}

RoutedCompletion::RoutedCompletion(base::ConnectionId route, Completion &&source) noexcept
    : route_(route), payload_(std::move(source)) {}

std::variant<RoutedCompletion, RouteError, protocol::ProtocolError> RoutedCompletion::success(
    const RoutedSearchTask &task, std::string_view body) {
    if (!task.valid()) {
        return RouteError::empty_payload;
    }
    auto result = Completion::success(*task.payload(), body);
    if (auto *error = std::get_if<protocol::ProtocolError>(&result)) {
        return *error;
    }
    return RoutedCompletion(task.route(), std::move(std::get<Completion>(result)));
}

std::variant<RoutedCompletion, RouteError, protocol::ProtocolError> RoutedCompletion::error(
    const RoutedSearchTask &task, protocol::ErrorStatus status) {
    if (!task.valid()) {
        return RouteError::empty_payload;
    }
    auto result = Completion::error(*task.payload(), status);
    if (auto *error = std::get_if<protocol::ProtocolError>(&result)) {
        return *error;
    }
    return RoutedCompletion(task.route(), std::move(std::get<Completion>(result)));
}

RoutedCompletion::RoutedCompletion(RoutedCompletion &&other) noexcept
    : route_(std::exchange(other.route_, {})), payload_(std::move(other.payload_)) {}

RoutedCompletion &RoutedCompletion::operator=(RoutedCompletion &&other) noexcept {
    if (this != &other) {
        payload_ = std::move(other.payload_);
        route_ = std::exchange(other.route_, {});
    }
    return *this;
}

bool RoutedCompletion::valid() const noexcept {
    return route_.valid() && payload_.valid();
}

base::ConnectionId RoutedCompletion::route() const noexcept {
    return route_;
}

const Completion *RoutedCompletion::payload() const & noexcept {
    return valid() ? &payload_ : nullptr;
}

} // namespace finch::service
