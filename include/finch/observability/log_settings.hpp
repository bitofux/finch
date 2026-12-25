/*
 * PROJECT : FINCH
 * FILE    : log_settings.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 日志配置
 */

#ifndef LOG_SETTINGS_HPP
#define LOG_SETTINGS_HPP

#include <string>
#include <string_view>

#include <finch/base/result.hpp>
#include <finch/config/flat_json.hpp>
#include <finch/observability/logger.hpp>

namespace finch::observability {

/** 日志相关启动配置；默认 info 并输出到 stderr。 */
struct LogSettings final {
    Level level = Level::info; // 最低级别；off 表示不输出
    std::string file;          // 空表示复制 stderr；非空表示新建轮转日志文件
    Rotation rotation;         // 文件大小与归档份数；stderr 不适用但仍校验范围
};

/**
 * 从平面 JSON 对象读取日志配置，同时要求 schema_version 为整数 1。
 * 允许的键：schema_version、log_level、log_file、log_max_bytes、log_max_files。
 * 失败上下文：config.json / config.argument / config.value。
 */
[[nodiscard]] base::Result<LogSettings> log_settings_from_object(const config::FlatObject &object);

/** 判断去掉前导 -- 后的键是否属于日志命令行选项。 */
[[nodiscard]] bool is_log_option(std::string_view key) noexcept;

/**
 * 应用单个日志选项：log-level、log-file、log-max-bytes 或 log-max-files。
 * value 为字符串，数字必须为规范十进制。
 * 失败上下文：config.argument（未知键）或 config.value（值非法）。
 */
[[nodiscard]] base::Result<void> apply_log_option(
    LogSettings &settings, std::string_view key, std::string_view value);

/** 训练后的组合校验，例如 off 与非空日志文件不相容。 */
[[nodiscard]] base::Result<void> validate_log_settings(const LogSettings &settings);

} // namespace finch::observability

#endif // LOG_SETTINGS_HPP
