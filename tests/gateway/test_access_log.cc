/*
 * PROJECT : FINCH
 * FILE    : test_access_log.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关访问日志测试
 */

#include "../support/check.hpp"

#include <cstdlib>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include <finch/gateway/access_log.hpp>

using namespace finch::gateway;

int main() {
    char path[] = "/tmp/finch-access-log-XXXXXX";
    const int fd = ::mkstemp(path);
    CHECK(fd >= 0);
    ::close(fd);

    CHECK(!AccessLog::create("/nonexistent-dir/x.log"));
    auto log = AccessLog::create(path);
    CHECK(log);

    AccessRecord record;
    record.request_id = "rid-1";
    record.frame_id = 18446744073709551615ULL;
    record.path = "/a\"\\\x01\xff" + std::string(600, 'p');
    record.status = 200;
    record.outcome = Outcome::ok;
    record.query_bytes = 5;
    log.value()->write(record);

    // 并发写：每行仍是完整 JSON
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 200; ++i) log.value()->write(record);
        });
    }
    for (auto &thread : threads) thread.join();

    std::ifstream input(path);
    std::string line;
    std::size_t lines = 0;
    while (std::getline(input, line)) {
        const auto json = nlohmann::json::parse(line);
        CHECK(json["request_id"] == "rid-1" && json["frame_id"] == "18446744073709551615");
        CHECK(json["status"] == 200 && json["outcome"] == "ok" && json["query_bytes"] == 5);
        CHECK(json["path"].get<std::string>().size() <= max_logged_path_bytes + 4);
        CHECK(json["ts"].get<std::string>().size() == 24);
        CHECK(!json.contains("query"));
        ++lines;
    }
    CHECK(lines == 801);
    ::unlink(path);
    return 0;
}
