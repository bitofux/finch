/*
 * PROJECT : FINCH
 * FILE    : log_settings.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 日志配置 
 */

#include <finch/observability/log_settings.hpp>

#include <charconv>
#include <cstdint>
#include <string>
#include <utility>
#include <cstddef>
#include <optional>

namespace finch::observability {

namespace {

constexpr std::uint64_t min_log_bytes = 2048;
constexpr std::uint64_t max_log_bytes = 1073741824;
constexpr std::uint64_t min_log_files = 1;
constexpr std::uint64_t max_log_files = 20;

// 解析规范十进制非负整数：不接受符号、前导零、空串和多余字符
bool parse_canonical_uint(std::string_view text, std::uint64_t &value) noexcept {
    if (text.empty() || (text.size() > 1 && text.front() == '0')) {
        return false;
    }
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

// 固定名称到日志级别；失败返回 nullopt
std::optional<Level> parse_level(std::string_view text) {
    if (text == "off")
        return Level::off;
    if (text == "debug")
        return Level::debug;
    if (text == "info")
        return Level::info;
    if (text == "warn")
        return Level::warn;
    if (text == "error")
        return Level::error;
    return std::nullopt;
}

// 给字段赋字符串值
base::Result<void> set_text(LogSettings &settings, std::string_view key, const std::string &value) {
    if (value.empty() || value.find('\0') != std::string::npos) {
        return base::Result<void>::failure(
            {"字段为空或含 NUL：" + std::string(key), "config.value"});
    }
    if (key == "log_level") {
        const auto level = parse_level(value);
        if (!level) {
            return base::Result<void>::failure({"未知日志级别", "config.value"});
        }
        settings.level = *level;
    } else if (key == "log_file") {
        settings.file = value;
    }
    return base::Result<void>::success();
}

// 给数字字段赋值并检查范围
base::Result<void> set_number(LogSettings &settings, std::string_view key, std::uint64_t value) {
    if (key == "log_max_bytes") {
        if (value < min_log_bytes || value > max_log_bytes) {
            return base::Result<void>::failure({"log_max_bytes 超出范围", "config.value"});
        }
        settings.rotation.max_bytes = static_cast<std::size_t>(value);
    } else if (key == "log_max_files") {
        if (value < min_log_files || value > max_log_files) {
            return base::Result<void>::failure({"log_max_files 超出范围", "config.value"});
        }
        settings.rotation.max_files = static_cast<std::size_t>(value);
    }
    return base::Result<void>::success();
}

} // namespace

base::Result<LogSettings> log_settings_from_object(const config::FlatObject &object) {
    using Output = base::Result<LogSettings>;
    // 1. schema_version 必须存在且为整数 1
    const auto schema = object.find("schema_version");
    if (schema == object.end()) {
        return Output::failure({"缺少 schema_version", "config.json"});
    }
    if (!std::holds_alternative<std::uint64_t>(schema->second)
        || std::get<std::uint64_t>(schema->second) != 1) {
        return Output::failure({"schema_version 必须为整数 1", "config.json"});
    }

    // 2. 逐个应用已知字段，拒绝未知键
    LogSettings settings;
    for (const auto &[key, value] : object) {
        if (key == "schema_version") {
            continue;
        }
        if (key == "log_level" || key == "log_file") {
            if (!std::holds_alternative<std::string>(value)) {
                return Output::failure({"字段类型错误：" + key, "config.value"});
            }
            auto applied = set_text(settings, key, std::get<std::string>(value));
            if (!applied) {
                return Output::failure(applied.error());
            }
        } else if (key == "log_max_bytes" || key == "log_max_files") {
            if (!std::holds_alternative<std::uint64_t>(value)) {
                return Output::failure({"字段类型错误：" + key, "config.value"});
            }
            auto applied = set_number(settings, key, std::get<std::uint64_t>(value));
            if (!applied) {
                return Output::failure(applied.error());
            }
        } else {
            return Output::failure({"未知配置字段：" + key, "config.argument"});
        }
    }

    // 3. 组合校验
    auto valid = validate_log_settings(settings);
    if (!valid) {
        return Output::failure(valid.error());
    }
    return Output::success(std::move(settings));
}

bool is_log_option(std::string_view key) noexcept {
    return key == "log-level" || key == "log-file" || key == "log-max-bytes"
           || key == "log-max-files";
}

base::Result<void> apply_log_option(
    LogSettings &settings, std::string_view key, std::string_view value) {
    using Output = base::Result<void>;
    if (!is_log_option(key)) {
        return Output::failure({"未知日志选项", "config.argument"});
    }
    if (value.empty() || value.find('\0') != std::string_view::npos) {
        return Output::failure({"选项值为空或含 NUL", "config.value"});
    }
    if (key == "log-level") {
        return set_text(settings, "log_level", std::string(value));
    }
    if (key == "log-file") {
        return set_text(settings, "log_file", std::string(value));
    }
    std::uint64_t number = 0;
    if (!parse_canonical_uint(value, number)) {
        return Output::failure({"日志数字选项必须为规范十进制", "config.value"});
    }
    return set_number(settings,
        key == "log-max-bytes" ? std::string_view("log_max_bytes")
                               : std::string_view("log_max_files"),
        number);
}

base::Result<void> validate_log_settings(const LogSettings &settings) {
    using Output = base::Result<void>;
    if (settings.level < Level::debug || settings.level > Level::off) {
        return Output::failure({"日志级别非法", "config.value"});
    }
    if (settings.level == Level::off && !settings.file.empty()) {
        return Output::failure({"关闭日志时不能指定日志文件", "config.value"});
    }
    if (settings.rotation.max_bytes < min_log_bytes
        || settings.rotation.max_bytes > max_log_bytes) {
        return Output::failure({"log_max_bytes 超出范围", "config.value"});
    }
    if (settings.rotation.max_files < min_log_files
        || settings.rotation.max_files > max_log_files) {
        return Output::failure({"log_max_files 超出范围", "config.value"});
    }
    return Output::success();
}

} // namespace finch::observability
