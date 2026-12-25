/*
 * PROJECT : FINCH
 * FILE    : test_log_settings.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <string>

#include <finch/observability/log_settings.hpp>

using namespace finch::observability;

int main() {
    // 1. 默认值与全字段覆盖
    {
        auto parsed = log_settings_from_object({{"schema_version", std::uint64_t(1)}});
        CHECK(parsed);
        CHECK(parsed.value().level == Level::info);
        CHECK(parsed.value().file.empty());
        CHECK(parsed.value().rotation.max_bytes == 10 * 1024 * 1024);
        CHECK(parsed.value().rotation.max_files == 3);

        auto custom = log_settings_from_object({{"schema_version", std::uint64_t(1)},
            {"log_level", std::string("debug")},
            {"log_file", std::string("run.jsonl")},
            {"log_max_bytes", std::uint64_t(2048)},
            {"log_max_files", std::uint64_t(20)}});
        CHECK(custom);
        CHECK(custom.value().level == Level::debug);
        CHECK(custom.value().file == "run.jsonl");
        CHECK(custom.value().rotation.max_bytes == 2048);
        CHECK(custom.value().rotation.max_files == 20);
    }

    // 2. schema_version 缺失或不为 1
    {
        CHECK(!log_settings_from_object({}));
        auto wrong = log_settings_from_object({{"schema_version", std::uint64_t(2)}});
        CHECK(!wrong);
        CHECK(wrong.error().context == "config.json");
        auto type = log_settings_from_object({{"schema_version", std::string("1")}});
        CHECK(!type);
        CHECK(type.error().context == "config.json");
    }

    // 3. 未知键、类型错误、范围错误
    {
        auto unknown = log_settings_from_object(
            {{"schema_version", std::uint64_t(1)}, {"port", std::uint64_t(9000)}});
        CHECK(!unknown);
        CHECK(unknown.error().context == "config.argument");

        auto type = log_settings_from_object(
            {{"schema_version", std::uint64_t(1)}, {"log_level", std::uint64_t(1)}});
        CHECK(!type);
        CHECK(type.error().context == "config.value");

        auto small = log_settings_from_object(
            {{"schema_version", std::uint64_t(1)}, {"log_max_bytes", std::uint64_t(2047)}});
        CHECK(!small);
        CHECK(small.error().context == "config.value");

        auto files = log_settings_from_object(
            {{"schema_version", std::uint64_t(1)}, {"log_max_files", std::uint64_t(0)}});
        CHECK(!files);
        CHECK(files.error().context == "config.value");

        auto level = log_settings_from_object(
            {{"schema_version", std::uint64_t(1)}, {"log_level", std::string("trace")}});
        CHECK(!level);
        CHECK(level.error().context == "config.value");
    }

    // 4. off 与非空日志文件不相容
    {
        auto conflict = log_settings_from_object({{"schema_version", std::uint64_t(1)},
            {"log_level", std::string("off")},
            {"log_file", std::string("run.jsonl")}});
        CHECK(!conflict);
        CHECK(conflict.error().context == "config.value");
    }

    // 5. CLI 单选项应用与组合校验
    {
        LogSettings settings;
        CHECK(is_log_option("log-level"));
        CHECK(!is_log_option("snapshot"));
        CHECK(apply_log_option(settings, "log-level", "warn"));
        CHECK(settings.level == Level::warn);
        CHECK(apply_log_option(settings, "log-file", "logs/run.jsonl"));
        CHECK(settings.file == "logs/run.jsonl");
        CHECK(apply_log_option(settings, "log-max-bytes", "4096"));
        CHECK(settings.rotation.max_bytes == 4096);
        CHECK(apply_log_option(settings, "log-max-files", "2"));
        CHECK(settings.rotation.max_files == 2);
        CHECK(validate_log_settings(settings));

        CHECK(!apply_log_option(settings, "port", "9000"));
        CHECK(!apply_log_option(settings, "log-max-bytes", "04096"));
        CHECK(!apply_log_option(settings, "log-max-files", "0"));
        CHECK(!apply_log_option(settings, "log-level", ""));

        CHECK(apply_log_option(settings, "log-level", "off"));
        auto invalid = validate_log_settings(settings);
        CHECK(!invalid);
        CHECK(invalid.error().context == "config.value");
    }

    std::cout << "ok\n";
    return 0;
}
