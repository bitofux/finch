/*
 * PROJECT : FINCH
 * FILE    : search_task.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 已准入的SEARCH/SUGGEST请求载荷
 */

#ifndef SEARCH_TASK_HPP
#define SEARCH_TASK_HPP

#include <cstddef>
#include <variant>

#include <finch/protocol/frame_codec.hpp>

namespace finch::service {

/**
 * 拥有已通过帧准入的SEARCH/SUGGEST请求，独立于Buffer和Connection；
 * 只定义跨线程载荷，不执行查询，不保存回调、连接指针或fd。
 */
class SearchTask final {
public:
    /**
     * 先完整准入，再仅允许SEARCH/SUGGEST；成功才移动源并清空源。
     */
    [[nodiscard]] static std::variant<SearchTask, protocol::ProtocolError> create(
        protocol::Frame &source, std::size_t max_body_bytes = protocol::frame_max_body_bytes);

    SearchTask(const SearchTask &) = delete;
    SearchTask &operator=(const SearchTask &) = delete;

    // 移动拥有请求与预算，源request_id与预算归零、Body清空
    SearchTask(SearchTask &&other) noexcept;
    SearchTask &operator=(SearchTask &&other) noexcept;
    ~SearchTask() noexcept = default;

    // true表示非移空载荷，不表示连接仍存活或业务字段已验证
    [[nodiscard]] bool valid() const noexcept;

    // 左值只读借用请求；移空返回nullptr
    [[nodiscard]] const protocol::Frame *request() const & noexcept;
    const protocol::Frame *request() const && = delete;

    // 按值返回本地Body预算，移空为0
    [[nodiscard]] std::size_t body_limit() const noexcept;

private:
    SearchTask(protocol::Frame &&source, std::size_t limit) noexcept;

    protocol::Frame request_; // 独占请求Body和关联号，只能整体移动
    std::size_t body_limit_;  // 创建时冻结的准入与响应预算，移空为0
};

} // namespace finch::service

#endif // SEARCH_TASK_HPP
