/*
 * PROJECT : FINCH
 * FILE    : connection_identity.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 连接路由身份与身份表
 */

#ifndef CONNECTION_IDENTIFY_HPP
#define CONNECTION_IDENTIFY_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace finch::base {

/**
 * 可复制的纯值路由身份，不借用 Connection 或 fd。
 */
struct ConnectionId final {
    std::uint32_t reactor_id = 0; // 所属 Reactor 编号，0 合法
    std::uint32_t slot_index = 0; // 固定连接槽下标，关闭后可复用
    std::uint64_t generation = 0; // 同槽单调非零代次，关闭后保留

    // 只判断代次非零，不能替代身份表存活校验
    [[nodiscard]] bool valid() const noexcept {
        return generation != 0;
    }

    friend bool operator==(ConnectionId a, ConnectionId b) noexcept {
        return a.reactor_id == b.reactor_id && a.slot_index == b.slot_index
               && a.generation == b.generation;
    }

    friend bool operator!=(ConnectionId a, ConnectionId b) noexcept {
        return !(a == b);
    }
};

/**
 * 身份激活失败原因，不转成线上协议状态。
 */
enum class IdentityError {
    invalid_slot,         // 槽下标越界
    already_live,         // 槽已有活跃连接
    generation_exhausted, // 该槽代次已用尽
    token_exhausted       // 全表 epoll token 已用尽
};

/**
 * 一次激活得到的完整身份和 epoll token。
 */
struct ConnectionRegistration final {
    ConnectionId identity;    // 固定身份值
    std::uint64_t poll_token; // 非零 epoll token；0 留给控制源
};

/**
 * 单个 Reactor 独占的固定容量身份表，只由所属 I/O 线程串行操作。
 * 不拥有 Connection 或 fd，只保存槽代次与 token 绑定。
 */
class ConnectionIdentityTable final {
public:
    // 容量须在 [1, 65536]，否则抛 std::invalid_argument
    explicit ConnectionIdentityTable(std::uint32_t reactor_id, std::size_t slots);
    ~ConnectionIdentityTable() noexcept = default;
    ConnectionIdentityTable(const ConnectionIdentityTable &) = delete;
    ConnectionIdentityTable &operator=(const ConnectionIdentityTable &) = delete;
    ConnectionIdentityTable(ConnectionIdentityTable &&) = delete;
    ConnectionIdentityTable &operator=(ConnectionIdentityTable &&) = delete;

    // 在空槽建立下一代身份和单调 token；失败不改表
    [[nodiscard]] std::variant<ConnectionRegistration, IdentityError> activate(
        std::size_t slot_index) noexcept;

    // 精确匹配当前身份才撤销绑定；重复或陈旧身份返回 false 且不改表
    [[nodiscard]] bool retire(ConnectionId identity) noexcept;

    // 检查身份是否仍为表中当前注册
    [[nodiscard]] bool matches(ConnectionId identity) const noexcept;

    // 按非零 epoll token 查找当前身份；未知或 token 0 返回 nullopt
    [[nodiscard]] std::optional<ConnectionId> lookup(std::uint64_t poll_token) const noexcept;

    // 固定槽容量
    [[nodiscard]] std::size_t capacity() const noexcept {
        return entries_.size();
    }

private:
    struct Entry {
        std::uint64_t generation = 0; // 最近成功激活代次，retire 不清零
        std::uint64_t token = 0;      // 当前活跃 token；0 表示无绑定
    };

    const std::uint32_t reactor_id_; // 构造时冻结的所属编号
    std::vector<Entry> entries_;     // 固定容量槽元数据
    std::uint64_t next_token_ = 1;   // 下一个 token；0 表示耗尽
};

} // namespace finch::base

#endif // CONNECTION_IDENTIFY_HPP
