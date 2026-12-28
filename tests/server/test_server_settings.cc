/*
 * PROJECT : FINCH
 * FILE    : test_server_settings.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 服务启动配置测试
 */

#include "../support/check.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <finch/server/server_settings.hpp>

using namespace finch::observability;
using namespace finch::server;

namespace {
namespace fs = std::filesystem;

struct TempDir {
    fs::path root;

    TempDir() {
        char pattern[] = "/tmp/finch-settings-XXXXXX";
        const char *made = ::mkdtemp(pattern);
        CHECK(made != nullptr);
        root = made;
    }

    ~TempDir() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

void write_file(const fs::path &path, const std::string &text) {
    std::ofstream file(path, std::ios::binary);
    file << text;
    file.close();
    CHECK(bool(file));
}

std::size_t expected_workers() {
    const auto hardware = std::thread::hardware_concurrency();
    const auto count = hardware > 1 ? static_cast<std::size_t>(hardware - 1) : 1U;
    return count > 64 ? 64 : count;
}

void expect_context(const std::vector<std::string> &arguments, const char *context) {
    auto result = load_server_settings(arguments);
    CHECK(!result);
    CHECK(result.error().context == context);
}

} // namespace

int main() {
    TempDir temp;
    const fs::path config = temp.root / "server.json";

    // 1. 默认值、显式必需字段与动态 worker 默认
    {
        auto loaded = load_server_settings({"--snapshot", "relative", "--version", "0"});
        CHECK(loaded);
        const auto &s = loaded.value();
        CHECK(s.log.level == Level::info);
        CHECK(s.log.file.empty());
        CHECK(s.log.rotation.max_bytes == 10 * 1024 * 1024);
        CHECK(s.log.rotation.max_files == 3);
        CHECK(s.service.parent == "relative");
        CHECK(s.service.version == 0);
        CHECK(s.service.tokenizer == "english");
        CHECK(s.service.hmm);
        CHECK(s.listen_address == "127.0.0.1");
        CHECK(s.server.workers == expected_workers());
        CHECK(s.server.task_capacity == 128);
        CHECK(s.server.completion_capacity == 256);
        CHECK(s.server.completion_budget == 16);
        CHECK(s.server.connection.max_connections == 256);
        CHECK(s.server.listen.port == 0);
        CHECK(s.server.listen.backlog == 128);
        CHECK(s.run_ms == 0);
        CHECK(s.shutdown_ms == 1000);
        CHECK(s.service.cache.capacity == 0);
        CHECK(s.version_file.empty());
    }

    // 2. 文件全字段与前后 CLI 覆盖；监听地址绑定源字符串
    {
        write_file(config,
            R"({"schema_version":1,"snapshot":"cwd-relative",
            "version":"18446744073709551615","listen_address":"::1",
            "workers":5,"port":12345,"backlog":17,"task_capacity":9,
            "max_connections":11,"completion_capacity":13,
            "completion_budget":5,"io_attempt_budget":7,"accept_attempt_budget":9,
            "max_body_bytes":1024,"read_byte_budget":33,"write_byte_budget":55,
            "output_low_bytes":25,"output_high_bytes":49,"output_hard_bytes":100,
            "idle_timeout_ms":19,"request_timeout_ms":29,"run_ms":59,"shutdown_ms":79,
            "hmm":false,"tokenizer":"cppjieba","dictionary":"dict","model":"hmm",
            "user_dictionary":"user","stopwords":"stop",
            "max_query_bytes":20,"max_top_k":2,"max_work":999,"max_output_bytes":123,
            "max_snapshot_bytes":5678,"max_resource_bytes":2345,
            "cache_capacity":8,"cache_bytes":4096,"cache_max_value_bytes":1024,
            "version_file":"ctl",
            "tcp_no_delay":true,"reuse_address":true,
            "log_level":"debug","log_file":"new-log","log_max_bytes":4096,"log_max_files":2})");
        auto loaded = load_server_settings(
            {"--workers", "6", "--config", config.string(), "--port", "0"});
        CHECK(loaded);
        auto moved = std::move(loaded).value();
        auto copied = moved;
        moved.listen_address = "127.0.0.1";
        const auto server = online_config(copied);
        CHECK(server.listen.address == "::1");
        CHECK(server.listen.family == finch::io::IpFamily::v6);
        CHECK(server.listen.address.data() == copied.listen_address.data());

        CHECK(copied.log.level == Level::debug);
        CHECK(copied.log.file == "new-log");
        CHECK(copied.log.rotation.max_bytes == 4096);
        CHECK(copied.log.rotation.max_files == 2);
        CHECK(copied.service.parent == "cwd-relative");
        CHECK(copied.service.version == UINT64_MAX);
        CHECK(copied.service.tokenizer == "cppjieba");
        CHECK(!copied.service.hmm);
        CHECK(copied.service.dictionary == "dict");
        CHECK(copied.service.model == "hmm");
        CHECK(copied.service.user == "user");
        CHECK(copied.service.stopwords == "stop");
        CHECK(copied.server.workers == 6);
        CHECK(copied.server.listen.port == 0);
        CHECK(copied.server.listen.backlog == 17);
        CHECK(copied.server.listen.reuse_address);
        CHECK(copied.server.task_capacity == 9);
        CHECK(copied.server.completion_capacity == 13);
        CHECK(copied.server.completion_budget == 5);
        CHECK(copied.server.connection.max_connections == 11);
        CHECK(copied.server.connection.io_attempt_budget == 7);
        CHECK(copied.server.reactor.accept_attempt_budget == 9);
        CHECK(copied.server.reactor.tcp_no_delay);
        CHECK(copied.server.connection.max_body_bytes == 1024);
        CHECK(copied.server.connection.read_byte_budget == 33);
        CHECK(copied.server.connection.write_byte_budget == 55);
        CHECK(copied.server.connection.output.low_bytes == 25);
        CHECK(copied.server.connection.output.high_bytes == 49);
        CHECK(copied.server.connection.output.hard_bytes == 100);
        CHECK(copied.server.connection.idle_timeout_ms == 19);
        CHECK(copied.server.connection.request_timeout_ms == 29);
        CHECK(copied.run_ms == 59);
        CHECK(copied.shutdown_ms == 79);
        CHECK(copied.service.query_bytes == 20);
        CHECK(copied.service.max_k == 2);
        CHECK(copied.service.work == 999);
        CHECK(copied.service.output_bytes == 123);
        CHECK(copied.service.snapshot_bytes == 5678);
        CHECK(copied.service.resource_bytes == 2345);
        CHECK(copied.service.cache.capacity == 8);
        CHECK(copied.service.cache.bytes == 4096);
        CHECK(copied.service.cache.max_value_bytes == 1024);
        CHECK(copied.version_file == "ctl");
    }

    // 3. IPv4 默认绑定与后续 CLI 覆盖
    {
        auto loaded = load_server_settings(
            {"--snapshot", "p", "--version", "1", "--listen-address", "0.0.0.0"});
        CHECK(loaded);
        auto config_value = online_config(loaded.value());
        CHECK(config_value.listen.family == finch::io::IpFamily::v4);
        CHECK(config_value.listen.address == "0.0.0.0");
        CHECK(config_value.listen.address.data() == loaded.value().listen_address.data());
    }

    // 4. 必需字段、CLI 结构、未知键、数值与范围
    {
        expect_context({}, "config.required");
        expect_context({"--snapshot", "p"}, "config.required");
        expect_context({"--version", "0"}, "config.required");
        expect_context({"--snapshot"}, "config.argument");
        expect_context({"--no-such", "1"}, "config.argument");
        expect_context({"--max_body_bytes", "10"}, "config.argument");
        expect_context({"--snapshot", "p", "--version", "1", "--workers", "2",
                            "--workers", "3"},
            "config.argument");
        expect_context({"--config", config.string(), "--config", config.string()},
            "config.argument");
        for (const auto *value : {"01", "+1", "-1", "18446744073709551616", " 1"}) {
            expect_context({"--snapshot", "p", "--version", value}, "config.value");
        }
        for (const auto *value : {"0", "65"}) {
            expect_context({"--snapshot", "p", "--version", "1", "--workers", value},
                "config.value");
        }
        expect_context({"--snapshot", "p", "--version", "1", "--port", "-1"}, "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--run-ms", "86400001"},
            "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--cache-capacity", "4097"},
            "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--cache-bytes", "0"},
            "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--cache-bytes", "100",
                            "--cache-max-value-bytes", "101"},
            "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--tcp-no-delay", "true"},
            "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--listen-address", "localhost"},
            "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--listen-address", "::1%lo"},
            "config.value");
    }

    // 5. 日志字段与跨字段组合
    {
        auto off = load_server_settings(
            {"--snapshot", "p", "--version", "1", "--log-level", "off"});
        CHECK(off);
        CHECK(off.value().log.level == Level::off);
        expect_context({"--snapshot", "p", "--version", "1", "--log-level", "off",
                            "--log-file", "log.jsonl"},
            "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--log-level", "verbose"},
            "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--log-max-bytes", "2047"},
            "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--log-max-files", "21"},
            "config.value");
    }

    // 6. 分词资源与输出水位组合
    {
        expect_context({"--snapshot", "p", "--version", "1", "--tokenizer", "cppjieba"},
            "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--tokenizer", "cppjieba",
                            "--dictionary", "d"},
            "config.value");
        CHECK(load_server_settings({"--snapshot", "p", "--version", "1", "--tokenizer",
                                        "cppjieba", "--dictionary", "d", "--model", "m"}));
        expect_context({"--snapshot", "p", "--version", "1", "--dictionary", "d"},
            "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--hmm", "on"}, "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--output-high-bytes", "100",
                            "--output-hard-bytes", "99"},
            "config.value");
        expect_context({"--snapshot", "p", "--version", "1", "--max-body-bytes", "2",
                            "--output-high-bytes", "25", "--output-hard-bytes", "27"},
            "config.value");
        CHECK(load_server_settings({"--snapshot", "p", "--version", "1", "--max-body-bytes",
                                        "2", "--output-low-bytes", "1", "--output-high-bytes",
                                        "2", "--output-hard-bytes", "26"}));
    }

    // 7. 配置文件严格性：类型、重复、结构、未知键与非法值不可被 CLI 掩盖
    {
        expect_context({"--config", (temp.root / "missing.json").string()}, "config.file");
        write_file(config, "");
        expect_context({"--config", config.string()}, "config.file");
        write_file(config, "[]");
        expect_context({"--config", config.string()}, "config.json");
        write_file(config, R"({"schema_version":2,"snapshot":"p","version":"1"})");
        expect_context({"--config", config.string()}, "config.json");
        write_file(config, R"({"schema_version":1,"snapshot":"p","version":"1"})");
        CHECK(load_server_settings({"--config", config.string()}));

        for (const auto *bad_json :
            {R"({"schema_version":1,"workers":1,"workers":2})",
                R"({"schema_version":1,"work\u0065rs":1,"workers":2})",
                R"({"schema_version":1,"workers":{"a":1}})",
                R"({"schema_version":1,"workers":[]})"}) {
            write_file(config, bad_json);
            expect_context({"--config", config.string(), "--snapshot", "p", "--version", "1"},
                "config.json");
        }
        for (const auto *bad_value :
            {R"({"schema_version":1,"workers":"2"})", R"({"schema_version":1,"workers":2.0})",
                R"({"schema_version":1,"workers":-1})", R"({"schema_version":1,"workers":null})",
                R"({"schema_version":1,"version":1})",
                R"({"schema_version":1,"version":"01"})",
                R"({"schema_version":1,"hmm":"off"})",
                R"({"schema_version":1,"listen_address":"bad"})",
                R"({"schema_version":1,"snapshot":"a\u0000b"})"}) {
            write_file(config, bad_value);
            expect_context({"--config", config.string(), "--snapshot", "p", "--version", "1"},
                "config.value");
        }
        write_file(config, R"({"schema_version":1,"unknown":1})");
        expect_context({"--config", config.string(), "--snapshot", "p", "--version", "1"},
            "config.argument");
        write_file(config, R"({"schema_version":1,"workers":0})");
        expect_context({"--config", config.string(), "--snapshot", "p", "--version", "1",
                            "--workers", "1"},
            "config.value");
        write_file(config, R"({"schema_version":1,"log_level":"verbose"})");
        expect_context({"--config", config.string(), "--snapshot", "p", "--version", "1",
                            "--log-level", "info"},
            "config.value");
    }

    std::cout << "ok\n";
    return 0;
}
