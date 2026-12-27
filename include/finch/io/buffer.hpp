/*
 * PROJECT : FINCH
 * FILE    : buffer.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 有界连续字节缓冲区
 */

#ifndef BUFFER_HPP
#define BUFFER_HPP

#include <cstddef>
#include <memory>
#include <string_view>

namespace finch::io {
// 单线程所属的连续字节缓冲区，不解释协议或调用系统I/O，不可复制、不可移动
class Buffer final {
public:
    // 创建带明确字节上限的Buffer;容量延迟分配
    explicit Buffer(std::size_t max_bytes, std::size_t initial_capacity = 0);

    // 禁止移动和拷贝
    Buffer(const Buffer &) = delete;
    Buffer &operator=(const Buffer &) = delete;
    Buffer(Buffer &&) = delete;
    Buffer &operator=(Buffer &&) = delete;

    // 未消费的字节数
    [[nodiscard]] std::size_t readable_bytes() const noexcept {
        return write_ - read_;
    }

    // 无需压缩或增长即可追加的尾部空间
    [[nodiscard]] std::size_t writable_bytes() const noexcept {
        return capacity_ - write_;
    }

    // 当前已分配数组大小
    [[nodiscard]] std::size_t capacity() const noexcept {
        return capacity_;
    }

    // 构造时指定的上限
    [[nodiscard]] std::size_t max_bytes() const noexcept {
        return max_bytes_;
    }

    // 借用可读区域；为空时返回空view
    [[nodiscard]] std::string_view readable_view() const noexcept;

    // 追加完整字节串，超限返回false且不修改内容
    [[nodiscard]] bool append(std::string_view bytes);

    // 消费可读区前缀；超过可读字节数返回false
    [[nodiscard]] bool consume(std::size_t bytes) noexcept;

    // 丢弃全部可读数据并归零索引，保留容量
    void clear() noexcept;

private:
    std::unique_ptr<char[]> storage_; // 独占数组，可读范围[read_,write_]
    const std::size_t max_bytes_;     // 终身不变的存储与可读上限
    std::size_t capacity_ = 0;
    std::size_t read_ = 0;  // 已消费前缀起点
    std::size_t write_ = 0; // 数据末端
};
} // namespace finch::io

#endif // BUFFER_HPP
