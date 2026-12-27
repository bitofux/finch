/*
 * PROJECT : FINCH
 * FILE    : routed_payload.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 带连接身份的请求与结果载荷
 */

#ifndef ROUTED_PAYLOAD_HPP
#define ROUTED_PAYLOAD_HPP

#include <string_view>
#include <variant>

#include <finch/base/connection_identity.hpp>
#include <finch/service/completion.hpp>
#include <finch/service/search_task.hpp>

namespace finch::service {

/**
 * 本地包装失败，与 codec 的 ProtocolError 和线上 ErrorStatus 分开。
 */
enum class RouteError {
    invalid_identity, // 身份代次为零
    empty_payload     // 请求或结果载荷已移空
};

/**
 * 同时拥有 ConnectionId 纯值与 SearchTask；移动后源身份清零且载荷移空。
 */
class RoutedSearchTask final {
public:
    // 先检查身份和载荷，成功才消费 SearchTask
    [[nodiscard]] static std::variant<RoutedSearchTask, RouteError> create(
        base::ConnectionId route, SearchTask &source) noexcept;

    RoutedSearchTask(const RoutedSearchTask &) = delete;
    RoutedSearchTask &operator=(const RoutedSearchTask &) = delete;

    // 转交身份与请求，源身份清零且载荷移空
    RoutedSearchTask(RoutedSearchTask &&other) noexcept;
    RoutedSearchTask &operator=(RoutedSearchTask &&other) noexcept;
    ~RoutedSearchTask() noexcept = default;

    // 判断包装是否有效，不证明连接仍存活
    [[nodiscard]] bool valid() const noexcept;

    // 按值取得路由身份，移空返回全零
    [[nodiscard]] base::ConnectionId route() const noexcept;

    // 左值只读借用请求；移空返回 nullptr
    [[nodiscard]] const SearchTask *payload() const & noexcept;
    const SearchTask *payload() const && = delete;

private:
    RoutedSearchTask(base::ConnectionId route, SearchTask &&source) noexcept;

    base::ConnectionId route_; // 目的连接身份纯值
    SearchTask payload_;       // 独占请求，不借用输入或连接
};

/**
 * 由 RoutedSearchTask 构造的独立结果，复制路由身份并复用 Completion。
 */
class RoutedCompletion final {
public:
    // 构造成功响应并复制路由身份，不消费 task
    [[nodiscard]] static std::variant<RoutedCompletion, RouteError, protocol::ProtocolError>
    success(const RoutedSearchTask &task, std::string_view body);

    // 构造固定安全错误响应并复制路由身份
    [[nodiscard]] static std::variant<RoutedCompletion, RouteError, protocol::ProtocolError> error(
        const RoutedSearchTask &task, protocol::ErrorStatus status);

    RoutedCompletion(const RoutedCompletion &) = delete;
    RoutedCompletion &operator=(const RoutedCompletion &) = delete;

    // 转交身份与结果，源身份清零且载荷移空
    RoutedCompletion(RoutedCompletion &&other) noexcept;
    RoutedCompletion &operator=(RoutedCompletion &&other) noexcept;
    ~RoutedCompletion() noexcept = default;

    // 判断结果是否有效，不证明连接仍存活或已发送
    [[nodiscard]] bool valid() const noexcept;

    // 按值取得路由身份，移空返回全零
    [[nodiscard]] base::ConnectionId route() const noexcept;

    // 左值只读借用响应；移空返回 nullptr
    [[nodiscard]] const Completion *payload() const & noexcept;
    const Completion *payload() const && = delete;

private:
    RoutedCompletion(base::ConnectionId route, Completion &&source) noexcept;

    base::ConnectionId route_; // 创建时复制，不允许单独改写目的地
    Completion payload_;       // 独占响应，不借用 task 或 Body
};

} // namespace finch::service

#endif // ROUTED_PAYLOAD_HPP
