/*
 * PROJECT : FINCH
 * FILE    : unique_fd.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : Linux文件描述符独占拥有者 
 */

#ifndef UNIQUE_FD_HPP
#define UNIQUE_FD_HPP

#include <cerrno>
#include <system_error>
#include <unistd.h>
#include <utility>

#include <finch/base/sys_result.hpp>

namespace finch::io {

/**
 * 独占一个 Linux fd；析构关闭一次，可移动不可复制。
 */
class UniqueFd final {
public:
    UniqueFd() noexcept = default;

    /** 接管一个调用方不再使用的 fd；不调用系统调用。 */
    explicit UniqueFd(int fd) noexcept : fd_(fd) {}

    /** 关闭拥有的 fd，忽略关闭错误。 */
    ~UniqueFd() noexcept {
        if (fd_ >= 0) {
            (void)::close(fd_);
        }
    }

    UniqueFd(const UniqueFd &) = delete;
    UniqueFd &operator=(const UniqueFd &) = delete;

    /** 转交拥有权，源对象变空。 */
    UniqueFd(UniqueFd &&other) noexcept : fd_(std::exchange(other.fd_, -1)) {}

    /** 关闭当前 fd 后接管源对象，源对象变空。 */
    UniqueFd &operator=(UniqueFd &&other) noexcept {
        if (this != &other) {
            reset();
            fd_ = std::exchange(other.fd_, -1);
        }
        return *this;
    }

    /** 借用底层 fd；为空时返回 -1。 */
    [[nodiscard]] int get() const & noexcept {
        return fd_;
    }

    int get() const && = delete;

    /** 是否持有 fd。 */
    [[nodiscard]] explicit operator bool() const noexcept {
        return fd_ >= 0;
    }

    /** 释放拥有权并返回原 fd，不关闭。 */
    [[nodiscard]] int release() noexcept {
        return std::exchange(fd_, -1);
    }

    /** 关闭当前 fd 并置空；返回关闭错误码。 */
    [[nodiscard]] std::error_code close() noexcept {
        const int fd = release();
        if (fd < 0) {
            return {};
        }
        return base::errno_code(::close(fd));
    }

    /** 关闭当前 fd 并接管新的 fd。 */
    void reset(int fd = -1) noexcept {
        if (fd_ >= 0) {
            (void)::close(fd_);
        }
        fd_ = fd;
    }

private:
    int fd_ = -1; // 独占的 fd；-1 表示空
};

/** fd 创建结果：UniqueFd 或 errno 错误码。 */
using FdResult = base::SysResult<UniqueFd>;

} // namespace finch::io

#endif // UNIQUE_FD_HPP
