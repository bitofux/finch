/*
 * PROJECT : FINCH
 * FILE    : access_log.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关访问日志（JSON Lines）
 */

#ifndef GATEWAY_ACCESS_LOG_HPP
#define GATEWAY_ACCESS_LOG_HPP

#include <cstddef>
#include <memory>
#include <mutex>
#include <string>

#include <finch/base/result.hpp>
#include <finch/gateway/gateway_task.hpp>
#include <finch/io/unique_fd.hpp>

namespace finch::gateway {

// 日志中 path 字段的字节上限，超出截断
inline constexpr std::size_t max_logged_path_bytes = 256;

/**
 * 线程安全的访问日志：每条记录一行 JSON，不含查询内容。不做级别与轮转。
 */
class AccessLog final {
public:
    /** file 为空时复制 stderr；否则以追加方式打开（不存在则创建，权限 0640）。 */
    [[nodiscard]] static base::Result<std::unique_ptr<AccessLog>> create(const std::string &file);

    /** 写一行；失败静默丢弃，不影响请求处理。 */
    void write(const AccessRecord &record) noexcept;

private:
    explicit AccessLog(io::UniqueFd fd) noexcept : fd_(std::move(fd)) {}

    io::UniqueFd fd_;  // 独占的日志目标
    std::mutex mutex_; // 保证一行不与其他线程交错
};

} // namespace finch::gateway

#endif // GATEWAY_ACCESS_LOG_HPP
