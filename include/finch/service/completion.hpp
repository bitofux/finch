/*
 * PROJECT : FINCH
 * FILE    : completion.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 拥有型响应载荷
 */

#ifndef COMPLETE_HPP
#define COMPLETE_HPP

#include <string_view>
#include <variant>

#include <finch/service/search_task.hpp>

namespace finch::service {

/**
 * 独占已准入的响应Frame，不借用task、Body输入或Connection；
 * 移动后源为空，不抛异常。
 */
class Completion final {
public:
    /**
     * 按task的预算复制并准入响应Body，映射SEARCH/SUGGEST响应，原值回传关联号。
     */
    [[nodiscard]] static std::variant<Completion, protocol::ProtocolError> success(
        const SearchTask &task, std::string_view body);

    /**
     * 复用固定安全诊断构造ERROR_RESPONSE，原值回传关联号。
     */
    [[nodiscard]] static std::variant<Completion, protocol::ProtocolError> error(
        const SearchTask &task, protocol::ErrorStatus status);

    Completion(const Completion &) = delete;
    Completion &operator=(const Completion &) = delete;

    // 移动响应，源request_id归零、Body清空
    Completion(Completion &&other) noexcept;
    Completion &operator=(Completion &&other) noexcept;
    ~Completion() noexcept = default;

    // true表示非移空的完整响应，不证明目标连接仍存活或结果已发送
    [[nodiscard]] bool valid() const noexcept;

    // 左值只读借用响应Frame；移空返回nullptr
    [[nodiscard]] const protocol::Frame *frame() const & noexcept;
    const protocol::Frame *frame() const && = delete;

    // 从右值取出拥有响应Frame，源移空；重复取出得到request_id为0的无效Frame
    [[nodiscard]] protocol::Frame take_frame() && noexcept;

private:
    explicit Completion(protocol::Frame &&frame) noexcept;

    protocol::Frame frame_; // 独占响应字节及关联号，只有整体移动或取出会改动
};

} // namespace finch::service

#endif // COMPLETE_HPP
