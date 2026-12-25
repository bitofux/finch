/*
 * PROJECT : FINCH
 * FILE    : test_server_metrics.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <unistd.h>
#include <cstdint>
#include <thread>
#include <vector>

#include <finch/observability/server_metrics.hpp>
#include <finch/observability/logger.hpp>

using namespace finch::observability;

int main() {
    // 1. 饱和加法不回绕
    {
        CHECK(add(1, 2) == 3);
        const auto max = std::numeric_limits<std::uint64_t>::max();
        CHECK(add(max, 1) == max);
        CHECK(add(max - 5, 10) == max);
    }

    // 2. 延迟六桶边界
    {
        Latency latency;
        latency.observe(0, true);
        latency.observe(100, true);
        latency.observe(101, false);
        latency.observe(1000, true);
        latency.observe(1000000, true);
        latency.observe(1000001, false);
        CHECK(latency.count == 6);
        CHECK(latency.failures == 2);
        CHECK(latency.sum_us == 0 + 100 + 101 + 1000 + 1000000 + 1000001);
        CHECK(latency.max_us == 1000001);
        CHECK(latency.buckets[0] == 2); // 0..100
        CHECK(latency.buckets[1] == 2); // 101..1000
        CHECK(latency.buckets[2] == 0); // 1001..10000
        CHECK(latency.buckets[3] == 0); // 10001..100000
        CHECK(latency.buckets[4] == 1); // 100001..1000000
        CHECK(latency.buckets[5] == 1); // >1000000
    }

    // 3. 查询计数并发更新并复制
    {
        QueryCounters counters;
        constexpr int threads = 4;
        constexpr int rounds = 1000;
        std::vector<std::thread> workers;
        for (int t = 0; t < threads; ++t) {
            workers.emplace_back([&counters, t] {
                for (int i = 0; i < rounds; ++i) {
                    counters.record(QueryKind::search, 5, (i + t) % 2 == 0);
                    counters.record(QueryKind::suggest, 50, true);
                }
            });
        }
        for (auto &worker : workers) {
            worker.join();
        }
        const auto totals = counters.snapshot();
        CHECK(totals.search.count == threads * rounds);
        CHECK(totals.suggest.count == threads * rounds);
        CHECK(totals.search.failures == threads * rounds / 2);
        CHECK(!totals.collection_failed);
    }

    // 4. 指标日志包含样本号与十族
    {
        int fds[2];
        CHECK(::pipe(fds) == 0);
        const auto saved = ::dup(2);
        CHECK(saved >= 0);
        CHECK(::dup2(fds[1], 2) >= 0);
        auto created = Logger::create(Level::info);
        CHECK(created);
        auto logger = std::move(created).value();
        CHECK(::dup2(saved, 2) >= 0);
        ::close(saved);
        ::close(fds[1]);

        Snapshot snapshot;
        snapshot.index.version = 9;
        snapshot.index.documents = 3;
        snapshot.index.terms = 4;
        snapshot.index.recommendation_terms = 5;
        snapshot.connections.active = 2;
        snapshot.queries.search.observe(150, true);
        logger->write_metrics(snapshot, 7);
        logger.reset();

        std::string text;
        char buffer[4096];
        for (;;) {
            const auto n = ::read(fds[0], buffer, sizeof(buffer));
            if (n <= 0) {
                break;
            }
            text.append(buffer, static_cast<std::size_t>(n));
        }
        ::close(fds[0]);

        CHECK(text.find("\"event\":\"metrics_snapshot\"") != std::string::npos);
        CHECK(text.find("\"metrics_schema_version\":2") != std::string::npos);
        CHECK(text.find("\"sample_id\":\"7\"") != std::string::npos);
        const char *families[] = {"connections",
            "network",
            "requests",
            "queues",
            "workers",
            "search",
            "suggest",
            "cache",
            "index",
            "shutdown"};
        for (const char *family : families) {
            const auto needle = std::string("\"metric_family\":\"") + family + "\"";
            CHECK(text.find(needle) != std::string::npos);
        }
        CHECK(text.find("\"index_version\":\"9\"") != std::string::npos);
        CHECK(text.find("\"active\":\"2\"") != std::string::npos);
        CHECK(text.find("\"collection_failed\":false") != std::string::npos);
    }

    // 5. write_query 从结果 Body 提取 results 数量
    {
        int fds[2];
        CHECK(::pipe(fds) == 0);
        const auto saved = ::dup(2);
        CHECK(saved >= 0);
        CHECK(::dup2(fds[1], 2) >= 0);
        auto created = Logger::create(Level::info);
        CHECK(created);
        auto logger = std::move(created).value();
        CHECK(::dup2(saved, 2) >= 0);
        ::close(saved);
        ::close(fds[1]);

        Record record;
        record.level = Level::info;
        record.event = Event::query_finished;
        logger->write_query(record, R"({"results":[1,2,3]})");
        logger.reset();

        std::string text;
        char buffer[4096];
        for (;;) {
            const auto n = ::read(fds[0], buffer, sizeof(buffer));
            if (n <= 0) {
                break;
            }
            text.append(buffer, static_cast<std::size_t>(n));
        }
        ::close(fds[0]);
        CHECK(text.find("\"result_count\":3") != std::string::npos);
    }

    std::cout << "ok\n";
    return 0;
}
