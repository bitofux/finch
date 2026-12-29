/*
 * PROJECT : FINCH
 * FILE    : buffer.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 有界连续字节缓冲区实现 
 */

#include <finch/io/buffer.hpp>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

namespace finch::io {
Buffer::Buffer(std::size_t max_bytes, std::size_t initial_capacity) : max_bytes_{max_bytes} {
    if (initial_capacity > max_bytes_) {
        throw std::invalid_argument{"buffer initial capacity exceeds limit"};
    }

    if (initial_capacity != 0) {
        storage_.reset(new char[initial_capacity]);
        capacity_ = initial_capacity;
    }
}

std::string_view Buffer::readable_view() const noexcept {
    return readable_bytes() == 0 ? std::string_view{}
                                 : std::string_view{storage_.get() + read_, readable_bytes()};
}

bool Buffer::append(std::string_view bytes) {
    // 空追加直接成功：尚未分配存储时不能把空指针交给 memmove
    if (bytes.empty()) {
        return true;
    }
    const auto readable = readable_bytes();

    // 先使用减法判断上限，避免可读长度与追加长度相加溢出
    if (bytes.size() > max_bytes_ - readable) {
        return false;
    }

    // 判断追加字节串的大小是否小于等于writable_bytes()
    if (bytes.size() <= writable_bytes()) {
        std::memmove(storage_.get() + write_, bytes.data(), bytes.size());
        write_ += bytes.size();
        return true;
    }

    // 若大于可写空间大小；则先保存当前缓冲区可读数据大小 + 即将写入的数据大小
    const auto required = readable + bytes.size();

    // 判断该required是否小于等于capacity
    if (required <= capacity_) { // 若小于，则表示可容纳即将写入的数据大小，无需扩容
        // 将可读数据压缩到头部
        std::string incoming{bytes};
        std::memmove(storage_.get(), storage_.get() + read_, readable);
        std::memcpy(storage_.get() + readable, incoming.data(), incoming.size());
    } else { // 若大于，则需要扩容，但需要注意容量的上限
        auto next = capacity_ == 0 ? std::min(std::size_t{1024}, max_bytes_) : capacity_;
        while (next < required) {
            next = next > max_bytes_ - next ? max_bytes_ : next * 2;
        }
        auto replacement = std::unique_ptr<char[]>{new char[next]};
        if (readable != 0) {
            std::memcpy(replacement.get(), storage_.get() + read_, readable);
        }
        std::memcpy(replacement.get() + readable, bytes.data(), bytes.size());
        storage_.swap(replacement);
        capacity_ = next;
    }
    read_ = 0;
    write_ = required;
    return true;
}

bool Buffer::consume(std::size_t bytes) noexcept {
    if (bytes > readable_bytes()) {
        return false;
    }

    read_ += bytes;

    if (read_ == write_) {
        clear();
    }

    return true;
}

void Buffer::clear() noexcept {
    read_ = 0;
    write_ = 0;
}
} // namespace finch::io
