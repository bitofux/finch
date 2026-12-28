/*
 * PROJECT : FINCH
 * FILE    : test_gateway_options.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关命令行选项测试
 */

#include "../support/check.hpp"

#include <string>
#include <vector>

#include <finch/gateway/options.hpp>

using finch::gateway::parse_gateway_options;

namespace {

bool accepts(std::vector<std::string> extra) {
    std::vector<std::string> arguments{"--backend-port", "9000"};
    arguments.insert(arguments.end(), extra.begin(), extra.end());
    return static_cast<bool>(parse_gateway_options(arguments));
}

} // namespace

int main() {
    // 1. 默认值
    {
        auto result = parse_gateway_options({"--backend-port", "9000"});
        CHECK(result);
        const auto &options = result.value();
        CHECK(options.config.backend_port == 9000 && options.config.backend_host == "127.0.0.1");
        CHECK(options.listen_address == "127.0.0.1" && options.port == 0);
        CHECK(options.workers == 16 && options.queue_capacity == 64);
        CHECK(options.config.read_timeout_ms == 5000 && options.config.backend_timeout_ms == 3000);
        CHECK(options.config.write_timeout_ms == 5000 && options.log_file.empty());
    }

    // 2. 全部覆盖
    {
        auto result = parse_gateway_options({"--backend-port", "1", "--backend-host", "10.0.0.2",
            "--listen-address", "::1", "--port", "8080", "--workers", "64", "--queue-capacity", "1024",
            "--read-timeout-ms", "1", "--backend-timeout-ms", "2", "--write-timeout-ms", "3",
            "--log-file", "a.log"});
        CHECK(result);
        const auto &options = result.value();
        CHECK(options.config.backend_host == "10.0.0.2" && options.listen_address == "::1");
        CHECK(options.port == 8080 && options.workers == 64 && options.queue_capacity == 1024);
        CHECK(options.config.read_timeout_ms == 1 && options.config.backend_timeout_ms == 2);
        CHECK(options.config.write_timeout_ms == 3 && options.log_file == "a.log");
    }

    // 3. 拒绝类
    CHECK(!parse_gateway_options({}));
    CHECK(!parse_gateway_options({"--backend-port", "0"}));
    CHECK(!parse_gateway_options({"--backend-port", "65536"}));
    CHECK(!parse_gateway_options({"--backend-port"}));
    CHECK(accepts({"--listen-address", "127.9.9.9"}));
    CHECK(!accepts({"--listen-address", "0.0.0.0"}));
    CHECK(!accepts({"--listen-address", "192.168.1.2"}));
    CHECK(!accepts({"--listen-address", "::"}));
    CHECK(!accepts({"--listen-address", "localhost"}));
    CHECK(!accepts({"--backend-host", "localhost"}));
    CHECK(!accepts({"--workers", "0"}));
    CHECK(!accepts({"--workers", "65"}));
    CHECK(!accepts({"--queue-capacity", "0"}));
    CHECK(!accepts({"--queue-capacity", "1025"}));
    CHECK(!accepts({"--read-timeout-ms", "0"}));
    CHECK(!accepts({"--port", "-1"}));
    CHECK(!accepts({"--port", "1", "--port", "2"}));
    CHECK(!accepts({"--backend-port", "9001"}));
    CHECK(!accepts({"--shutdown-ms", "1"}));
    CHECK(!accepts({"--log-file", ""}));
    return 0;
}
