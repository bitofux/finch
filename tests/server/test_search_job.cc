/*
 * PROJECT : FINCH
 * FILE    : test_search_job.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : Worker查询任务与提交者测试 
 */

#include "../support/check.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/snapshot_version.hpp>
#include <finch/document/document.hpp>
#include <finch/index/inverted_index.hpp>
#include <finch/index/lexicon.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/io/eventfd_wakeup.hpp>
#include <finch/server/search_job.hpp>
#include <finch/snapshot/manifest.hpp>
#include <finch/snapshot/writer.hpp>

using namespace finch::protocol;
using namespace finch::server;
using namespace finch::service;
using finch::base::ConnectionId;
using finch::base::DocumentId;
using finch::base::SnapshotVersion;
using finch::document::Document;
using finch::index::InvertedIndex;
using finch::index::IndexDocument;
using finch::index::RecommendationDictionary;
using finch::index::WeightedIndex;
using finch::snapshot::sha256_bytes;
using finch::snapshot::SnapshotMetadata;
using finch::snapshot::SnapshotWriteLimits;
using finch::snapshot::write_snapshot;
using finch::text::RecommendationFrequencies;

namespace {
namespace fs = std::filesystem;

const SnapshotWriteLimits write_limits{
    {{10000, 100000}, 100, 1000000, 100000}, {10000, 1000000, 10000000}};

struct Fixture {
    std::vector<Document> records;
    WeightedIndex search;
    RecommendationDictionary recommendation;
};

Fixture make_fixture() {
    std::vector<Document> records{{DocumentId{0}, "a.txt", "甲", "blue red", std::string{"http://h/docs/a.txt"}}};
    const std::vector<IndexDocument> input{{DocumentId{0}, {{{"blue", 1}, {"red", 1}}, 2}}};
    auto raw =
        InvertedIndex::build(input, {{1000, 10000, 1000, 1000, 10000}, 100, 10000, 100000, 100});
    CHECK(raw);
    auto weighted = WeightedIndex::build(std::move(raw).value(), {100, 1000, 10000});
    CHECK(weighted);
    const RecommendationFrequencies frequencies{{{"blue", 2}, {"red", 8}}, 10, 5};
    auto rec = RecommendationDictionary::build(
        frequencies, {{1000, 10000, 1000, 1000, 10000}, 100, 100000, 1000, 10000});
    CHECK(rec);
    return {std::move(records), std::move(weighted).value(), std::move(rec).value()};
}

SnapshotMetadata metadata(std::uint64_t version) {
    return {SnapshotVersion{version},
        "test-build-1",
        {sha256_bytes("search-input").value(), sha256_bytes("search-config").value()},
        {sha256_bytes("recommendation-input").value(),
            sha256_bytes("recommendation-config").value()}};
}

struct TempParent {
    fs::path root;

    TempParent() {
        root = fs::temp_directory_path()
               / ("finch-search-job-test-"
                   + sha256_bytes(std::to_string(reinterpret_cast<std::uintptr_t>(this)))
                       .value()
                       .substr(0, 12));
        fs::create_directories(root);
        fs::permissions(root, fs::perms::owner_all, fs::perm_options::replace);
    }

    ~TempParent() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

bool publish(TempParent &parent) {
    auto fixture = make_fixture();
    return static_cast<bool>(write_snapshot(parent.root.string(),
        fixture.records,
        fixture.search,
        fixture.recommendation,
        metadata(42),
        write_limits));
}

std::unique_ptr<SearchService> make_service(
    const TempParent &parent, std::size_t cache_capacity = 0) {
    SearchServiceConfig config;
    config.parent = parent.root.string();
    config.version = 42;
    config.cache.capacity = cache_capacity;
    auto created = SearchService::create(config);
    CHECK(created);
    return std::move(created).value();
}

SearchTask make_task(MessageType type, const std::string &body, std::uint64_t id = 7) {
    Frame source{type, 0, id, body};
    auto result = SearchTask::create(source);
    CHECK(std::holds_alternative<SearchTask>(result));
    return std::get<SearchTask>(std::move(result));
}

RoutedSearchTask make_routed(
    ConnectionId route, MessageType type, const std::string &body, std::uint64_t id = 7) {
    auto task = make_task(type, body, id);
    auto result = RoutedSearchTask::create(route, task);
    CHECK(std::holds_alternative<RoutedSearchTask>(result));
    return std::get<RoutedSearchTask>(std::move(result));
}

} // namespace

int main() {
    // 1. SEARCH 成功：结果入队、eventfd 通知、查询指标记录
    {
        TempParent parent;
        CHECK(publish(parent));
        auto service = make_service(parent);
        auto created = finch::io::create_eventfd_wakeup();
        CHECK(std::holds_alternative<finch::io::UniqueFd>(created));
        auto fd = std::move(std::get<finch::io::UniqueFd>(created));
        CompletionQueue queue(0, 4);
        std::atomic<int> error{0};
        finch::observability::QueryCounters metrics;
        auto job = std::make_unique<SearchJob>(*service,
            CompletionTarget{&queue, fd.get()},
            error,
            nullptr,
            metrics,
            std::make_unique<RoutedSearchTask>(
                make_routed({0, 0, 1}, MessageType::search_request, R"({"query":"blue"})", 7)));
        job->execute();
        CHECK(error.load() == 0);
        auto completion = queue.try_pop();
        CHECK(completion && completion->valid());
        CHECK(completion->route() == (ConnectionId{0, 0, 1}));
        CHECK(completion->payload()->frame()->message_type == MessageType::search_response);
        CHECK(completion->payload()->frame()->request_id == 7);
        CHECK(completion->payload()->frame()->body.find("\"results\":[") != std::string::npos);
        const auto totals = metrics.snapshot();
        CHECK(totals.search.count == 1 && totals.search.failures == 0);
        CHECK(totals.suggest.count == 0);
        const auto drained = finch::io::drain_eventfd(fd.get());
        CHECK(drained.state == finch::io::EventFdDrainState::drained);
        CHECK(drained.successful_reads >= 1);
    }

    // 2. 业务错误：生成固定错误响应，指标记失败
    {
        TempParent parent;
        CHECK(publish(parent));
        auto service = make_service(parent);
        auto created = finch::io::create_eventfd_wakeup();
        auto fd = std::move(std::get<finch::io::UniqueFd>(created));
        CompletionQueue queue(0, 4);
        std::atomic<int> error{0};
        finch::observability::QueryCounters metrics;
        auto job = std::make_unique<SearchJob>(*service,
            CompletionTarget{&queue, fd.get()},
            error,
            nullptr,
            metrics,
            std::make_unique<RoutedSearchTask>(
                make_routed({0, 0, 2}, MessageType::search_request, R"({"query":""})", 8)));
        job->execute();
        CHECK(error.load() == 0);
        auto completion = queue.try_pop();
        CHECK(completion
              && completion->payload()->frame()->message_type == MessageType::error_response);
        CHECK(completion->payload()->frame()->status
              == static_cast<std::uint16_t>(ErrorStatus::invalid_request));
        const auto totals = metrics.snapshot();
        CHECK(totals.search.count == 1 && totals.search.failures == 1);
    }

    // 3. 通知失败记录首因；队列关闭时静默丢弃不报错
    {
        TempParent parent;
        CHECK(publish(parent));
        auto service = make_service(parent);
        CompletionQueue queue(0, 4);
        std::atomic<int> error{0};
        finch::observability::QueryCounters metrics;
        auto job = std::make_unique<SearchJob>(*service,
            CompletionTarget{&queue, -1},
            error,
            nullptr,
            metrics,
            std::make_unique<RoutedSearchTask>(
                make_routed({0, 0, 3}, MessageType::search_request, R"({"query":"blue"})", 9)));
        job->execute();
        CHECK(error.load() == EBADF);
        CHECK(queue.try_pop() != nullptr);

        CompletionQueue closed_queue(0, 4);
        closed_queue.close();
        std::atomic<int> closed_error{0};
        auto closed_job = std::make_unique<SearchJob>(*service,
            CompletionTarget{&closed_queue, -1},
            closed_error,
            nullptr,
            metrics,
            std::make_unique<RoutedSearchTask>(
                make_routed({0, 0, 4}, MessageType::search_request, R"({"query":"blue"})", 10)));
        closed_job->execute();
        CHECK(closed_error.load() == 0);
        CHECK(!closed_queue.try_pop());
    }

    // 4. Submitter：提交到 WorkerPool，拒绝时保留源
    {
        TempParent parent;
        CHECK(publish(parent));
        auto service = make_service(parent);
        auto created = finch::io::create_eventfd_wakeup();
        auto fd = std::move(std::get<finch::io::UniqueFd>(created));
        CompletionQueue queue(0, 4);
        std::atomic<int> error{0};
        finch::observability::QueryCounters metrics;
        finch::concurrency::WorkerPool pool(1, 4);
        Submitter submitter(*service, error, nullptr, metrics);
        submitter.bind(CompletionTarget{&queue, fd.get()}, &pool);

        auto routed = std::make_unique<RoutedSearchTask>(
            make_routed({0, 0, 5}, MessageType::suggest_request, R"({"key":"blue"})", 11));
        CHECK(submitter.try_submit(routed) == finch::concurrency::TaskSubmitResult::accepted);
        CHECK(!routed);
        std::unique_ptr<RoutedCompletion> completion;
        for (int i = 0; i < 500 && !completion; ++i) {
            completion = queue.try_pop();
            if (!completion) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        CHECK(completion
              && completion->payload()->frame()->message_type == MessageType::suggest_response);
        CHECK(completion->payload()->frame()->request_id == 11);
        CHECK(error.load() == 0);

        pool.request_stop();
        pool.join();
        auto rejected = std::make_unique<RoutedSearchTask>(
            make_routed({0, 0, 6}, MessageType::search_request, R"({"query":"blue"})", 12));
        CHECK(submitter.try_submit(rejected) == finch::concurrency::TaskSubmitResult::closed);
        CHECK(rejected && rejected->valid());
    }

    // 5. Debug 日志记录本次缓存观察值与快照版本
    {
        TempParent parent;
        CHECK(publish(parent));
        auto service = make_service(parent, 4);
        const auto log_path = (parent.root / "search-job.jsonl").string();
        auto created_logger =
            finch::observability::Logger::create(finch::observability::Level::debug, log_path);
        CHECK(created_logger);
        auto logger = std::move(created_logger).value();
        auto created = finch::io::create_eventfd_wakeup();
        CHECK(std::holds_alternative<finch::io::UniqueFd>(created));
        auto fd = std::move(std::get<finch::io::UniqueFd>(created));
        CompletionQueue queue(0, 4);
        std::atomic<int> error{0};
        finch::observability::QueryCounters metrics;
        const auto run_job = [&](std::uint64_t id) {
            auto job = std::make_unique<SearchJob>(*service,
                CompletionTarget{&queue, fd.get()},
                error,
                logger.get(),
                metrics,
                std::make_unique<RoutedSearchTask>(make_routed(
                    {0, 0, 7}, MessageType::search_request, R"({"query":"blue"})", id)));
            job->execute();
            CHECK(error.load() == 0);
            CHECK(queue.try_pop() != nullptr);
        };
        run_job(20);
        run_job(21);
        logger.reset();
        std::ifstream input(log_path, std::ios::binary);
        const std::string text{
            std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        CHECK(text.find("\"module\":\"cache\"") != std::string::npos);
        CHECK(text.find("\"event\":\"cache_lookup\"") != std::string::npos);
        CHECK(text.find("\"cache_state\":\"miss\"") != std::string::npos);
        CHECK(text.find("\"cache_state\":\"hit\"") != std::string::npos);
        CHECK(text.find("\"index_version\":\"42\"") != std::string::npos);
    }

    std::cout << "ok\n";
    return 0;
}
