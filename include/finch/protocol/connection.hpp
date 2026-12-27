/*
 * PROJECT : FINCH
 * FILE    : connection.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 连接读取、输出与单在途门禁实现 
 */

#ifndef CONNECTION_HPP
#define CONNECTION_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <system_error>

#include <finch/io/buffer.hpp>
#include <finch/io/unique_fd.hpp>
#include <finch/observability/server_metrics.hpp>
#include <finch/protocol/frame_codec.hpp>

namespace finch::protocol {

/**
 * 输出未发送线字节阈值；全0自动按24+max_body解析，其他组合须显式完整配置。
 */
struct OutputWatermarks final {
    std::size_t low_bytes = 0;  // 降到此值或以下解除输出暂停，不解除请求pending
    std::size_t high_bytes = 0; // 达到此值或以上暂停读取，低高之间保持前态
    std::size_t hard_bytes = 0; // 完整响应线字节硬限，不截断；不是RSS或内核发送缓存上限
};

// 解析默认值并验证0<=low<high<=hard<=24+max_body，hard至少26字节
[[nodiscard]] OutputWatermarks checked_output_watermarks(
    std::size_t max_body_bytes, OutputWatermarks watermarks = {});

/**
 * 本轮读取停止原因；budget_exhausted不表示内核或缓冲区已经排空。
 */
enum class ReadStop {
    request,          // 完整头合法，request有值；Body拒绝见body_error
    request_pending,  // 上一交付尚未finish_request，零解码/recv
    would_block,      // recv返回EAGAIN/EWOULDBLOCK，保留半帧
    budget_exhausted, // 字节或尝试预算到达，保留余量
    invalid_budget,   // 零字节或零尝试预算，EINVAL，无解码无recv
    peer_eof,         // 空输入时recv返回0，读取终止并关闭fd
    truncated,        // EOF时残留不完整帧，读取终止，不发布部分请求
    header_error,     // decode_next拒绝头，不猜ID或重同步，终止并关闭
    io_error,         // 收发系统失败，终止并保留首个I/O诊断
    local_failure,    // 本地分配或库异常曾传播，连接已终止
    closed            // 显式关闭；后续调用无I/O
};

/**
 * 本轮读取结果；只有request分支携带独立Frame，计数仅指本轮。
 */
struct ReadResult final {
    ReadStop stop = ReadStop::budget_exhausted; // 本轮停止原因
    std::size_t attempts = 0;                   // 实际recv尝试次数，含EINTR、EAGAIN、EOF与失败
    std::size_t bytes = 0;                      // 本轮从内核取得字节数；缓存帧交付可为0
    std::optional<Frame> request;               // 独占Body，连接关闭后仍有效
    std::optional<DecodeError> header_error;    // 头拒绝首因，无受信请求ID
    std::optional<ProtocolError> body_error;    // 合法头的Body拒绝，不验证业务字段
    std::error_code error;                      // 原系统errno或零预算EINVAL
};

/**
 * 响应入队结果；所有拒绝都不改变连接、输出或调用方Frame。
 */
enum class QueueStop {
    queued,           // 完整线字节已复制进输出Buffer，尚未send
    closed,           // 连接已终止
    no_request,       // 没有本连接交付的在途请求
    response_pending, // 本请求已接纳一个响应，排空后也不能重复入队
    request_mismatch, // ID或成功类型不匹配；Body拒绝的请求只能用错误响应
    protocol_error,   // codec拒绝响应字段或Body，详protocol_error
    output_limit      // 合法完整响应线字节超过输出硬限，不编码不复制不发送
};

/**
 * 响应入队的值结果；protocol_error只在同名分支有值。
 */
struct QueueResult final {
    QueueStop stop;
    std::optional<ProtocolError> protocol_error = {};
};

/**
 * 输出发送停止原因；drained只证明字节交给本机内核。
 */
enum class WriteStop {
    drained,          // 输出为空；上层可finish_request
    would_block,      // EAGAIN/EWOULDBLOCK，保留精确后缀和写意向
    budget_exhausted, // 字节或尝试预算到达，仍有后缀，保持写意向
    invalid_budget,   // 非空输出遇零预算，EINVAL，无send
    io_error,         // 发送失败或非空send无进展，连接关闭
    closed            // 其他原因终止，无send
};

/**
 * 本轮发送计数及停止原因。
 */
struct WriteResult final {
    WriteStop stop = WriteStop::drained;
    std::size_t attempts = 0; // 每次send均计数，含EINTR、EAGAIN、错误
    std::size_t bytes = 0;    // 本轮实际交给内核的字节，不含已缓存数据
    std::error_code error;    // 原errno、invalid_budget的EINVAL或无进展的EIO
};

/**
 * 独占已连接流socket和输入/输出Buffer，每次最多交付一个请求。
 * 同一对象只由所属I/O线程串行操作；不可复制、不可移动。
 */
class Connection final {
public:
    /**
     * 配置与初始存储成功后才转交fd；非法配置抛std::invalid_argument，fd保持原拥有者。
     */
    explicit Connection(io::UniqueFd &&socket,
        std::size_t max_body_bytes = frame_max_body_bytes,
        std::size_t initial_capacity = 0);

    /**
     * 显式输出水位版本；前置条件与fd交接同三参构造。
     */
    Connection(io::UniqueFd &&socket,
        std::size_t max_body_bytes,
        std::size_t initial_capacity,
        OutputWatermarks output);

    ~Connection() = default;
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;
    Connection(Connection &&) = delete;
    Connection &operator=(Connection &&) = delete;

    // 借用fd；close或终止后为-1
    [[nodiscard]] int get() const & noexcept {
        return socket_.get();
    }

    int get() const && = delete;

    // 返回尚未消费的输入字节数
    [[nodiscard]] std::size_t buffered_bytes() const noexcept {
        return input_.readable_bytes();
    }

    // 上一请求（含Body拒绝）是否尚未完成
    [[nodiscard]] bool request_pending() const noexcept {
        return pending_;
    }

    // 尚未交给内核的输出字节数
    [[nodiscard]] std::size_t output_bytes() const noexcept {
        return output_.readable_bytes();
    }

    // 所属线程按值读取累计I/O与缓冲峰值
    [[nodiscard]] observability::ConnectionIo io_stats() const noexcept {
        return io_;
    }

    // 达到高位保持暂停，真实send降到低位或close才解除
    [[nodiscard]] bool output_backpressured() const noexcept {
        return output_paused_;
    }

    // 输出非空且fd有效时需要EPOLLOUT
    [[nodiscard]] bool needs_write() const noexcept {
        return socket_.get() >= 0 && output_.readable_bytes() != 0;
    }

    // 为本连接的在途请求接纳一个拥有型响应
    [[nodiscard]] QueueResult queue_response(const Frame &response);

    // 按字节与尝试预算发送输出前缀，保留短写后缀
    [[nodiscard]] WriteResult flush_output(
        std::size_t byte_budget = 65536, std::size_t attempt_budget = 16) noexcept;

    // 先拆缓存首帧，再按预算recv，最多交付一帧
    [[nodiscard]] ReadResult read_request(
        std::size_t byte_budget = 65536, std::size_t attempt_budget = 16);

    // 上层确认响应完成后解除门禁，不自动读取
    [[nodiscard]] bool finish_request() noexcept;

    // 显式丢弃输入输出、解除门禁并关闭fd一次
    [[nodiscard]] std::error_code close() noexcept;

private:
    observability::ConnectionIo io_;               // 仅所属线程累计；终止后保留已发生的I/O
    const OutputWatermarks output_watermarks_;     // 构造时解析的固定输出阈值
    io::Buffer input_;                             // 输入上限24+max_body_bytes，终止清可读区不缩容
    io::Buffer output_;                            // 完整响应的未发送后缀，consume推进写偏移
    io::UniqueFd socket_;                          // 已连接fd，终止或close清空，析构只关闭一次
    const std::size_t max_body_bytes_;             // 拆帧与Body准入共用的固定上限
    bool pending_ = false;                         // 已交付但未完成的逻辑请求
    bool response_queued_ = false;                 // 本请求已接纳响应，排空后仍防重复发送
    bool output_paused_ = false;                   // 高/低水位滞回状态
    bool body_rejected_ = false;                   // Body错误只允许关联错误响应
    std::uint64_t pending_id_ = 0;                 // 在途受信请求ID
    MessageType pending_type_ = MessageType::ping; // 在途受信请求类型
    WriteStop write_terminal_ = WriteStop::closed; // 发送失败重复查询保持io_error
    ReadStop terminal_ = ReadStop::closed;         // fd为空时的终止原因
    std::optional<DecodeError> terminal_header_;   // 终止头诊断
    std::error_code terminal_error_;               // 终止系统诊断，关闭错误不覆盖

    // 清空输入输出与请求状态并记录终止原因，不关闭fd
    void reset_state(ReadStop reason,
        std::optional<DecodeError> header = {},
        std::error_code error = {}) noexcept;

    // 记录终止原因并关闭fd一次
    void terminate(ReadStop reason,
        std::optional<DecodeError> header = {},
        std::error_code error = {}) noexcept;
};

} // namespace finch::protocol

#endif // CONNECTION_HPP
