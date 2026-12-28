/*
 * PROJECT : FINCH
 * FILE    : test_loader.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-28
 * BRIEF   : 后台快照加载器测试
 */

#include "support/check.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/snapshot_version.hpp>
#include <finch/document/document.hpp>
#include <finch/index/inverted_index.hpp>
#include <finch/index/lexicon.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/snapshot/loader.hpp>
#include <finch/snapshot/manifest.hpp>
#include <finch/snapshot/writer.hpp>

using finch::base::DocumentId;
using finch::base::SnapshotVersion;
using finch::document::Document;
using finch::index::InvertedIndex;
using finch::index::IndexDocument;
using finch::index::RecommendationDictionary;
using finch::index::WeightedIndex;
using finch::snapshot::sha256_bytes;
using finch::snapshot::SnapshotLoadCompletion;
using finch::snapshot::SnapshotLoader;
using finch::snapshot::SnapshotLoadRequest;
using finch::snapshot::SnapshotLoadSubmit;
using finch::snapshot::SnapshotManager;
using finch::snapshot::SnapshotMetadata;
using finch::snapshot::SnapshotReadLimits;
using finch::snapshot::SnapshotWriteLimits;
using finch::snapshot::write_snapshot;
using finch::text::RecommendationFrequencies;

namespace {
namespace fs = std::filesystem;

const SnapshotWriteLimits write_limits{
    {{10000, 100000}, 100, 1000000, 100000}, {10000, 1000000, 10000000}};

SnapshotReadLimits read_limits() {
    return {{{10000, 100000}, 100, 1000000, 100000},
        {10000000, 1000000, 10000000},
        {{1000, 100000, 1000, 1000, 100000}, 100, 100000, 1000000, 100},
        {{1000, 100000, 1000, 1000, 100000}, 100, 1000000, 1000, 10000}};
}

struct Fixture {
    std::vector<Document> records; // 三篇文档，含空文档与最大 ID
    WeightedIndex search;          // 搜索索引与权重
    RecommendationDictionary recommendation; // 推荐词典
};

Fixture make_fixture() {
    constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();
    std::vector<Document> records{
        {DocumentId{maximum}, "last.txt", "末篇", "blue red", std::string{"http://h/docs/last.txt"}},
        {DocumentId{0}, "empty.txt", "", "", std::string{"http://h/docs/empty.txt"}},
        {DocumentId{7},
            "orig.txt",
            "原创标题",
            "red red blue",
            std::string{"https://example.com/7"}}};
    const std::vector<IndexDocument> input{{DocumentId{maximum}, {{{"blue", 1}, {"red", 1}}, 2}},
        {DocumentId{0}, {{}, 0}},
        {DocumentId{7}, {{{"blue", 1}, {"red", 2}}, 3}}};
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
    fs::path root; // 唯一临时父目录

    TempParent() {
        root = fs::temp_directory_path()
               / ("finch-loader-test-"
                   + sha256_bytes(std::to_string(reinterpret_cast<std::uintptr_t>(this)))
                         .value()
                         .substr(0, 12));
        fs::create_directories(root);
    }

    ~TempParent() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

void publish(const TempParent &parent, const Fixture &fixture, std::uint64_t version) {
    auto published = write_snapshot(parent.root.string(),
        fixture.records,
        fixture.search,
        fixture.recommendation,
        metadata(version),
        write_limits);
    CHECK(published);
}

SnapshotLoadRequest request(const TempParent &parent, std::uint64_t version) {
    return SnapshotLoadRequest{parent.root.string(), SnapshotVersion{version}, read_limits()};
}

SnapshotLoadCompletion completed(SnapshotLoader &loader) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        if (auto result = loader.take_completed()) {
            return std::move(*result);
        }
        std::this_thread::yield();
    } while (std::chrono::steady_clock::now() < deadline);
    CHECK(false);
    return {};
}

} // namespace

int main() {
    const auto fixture = make_fixture();
    TempParent parent;
    publish(parent, fixture, 42);
    publish(parent, fixture, 43);

    auto opened = SnapshotManager::open(parent.root.string(), SnapshotVersion{42}, read_limits());
    CHECK(opened);
    auto manager = std::move(opened).value();
    const auto current = manager->current();

    // 1. 提交后接受任务，加载中与结果未取走时都拒绝新任务；成功不发布 current
    {
        SnapshotLoader loader(*manager);
        CHECK(!loader.take_completed());

        auto first = request(parent, 43);
        CHECK(loader.try_submit(first) == SnapshotLoadSubmit::accepted);
        first.parent_path = "discarded source path";
        CHECK(loader.try_submit(request(parent, 42)) == SnapshotLoadSubmit::busy);

        const auto done = completed(loader);
        CHECK(done.requested_version == 43);
        CHECK(done.report != nullptr && !done.exception);
        CHECK(done.report->requested_version == 43);
        CHECK(done.report->outcome);
        CHECK(done.report->outcome.value()->manifest()->snapshot == SnapshotVersion{43});
        CHECK(manager->current() == current);
        CHECK(manager->last_load() == done.report);
        CHECK(!loader.take_completed());

        // 取走结果后槽位释放，可在同一 Loader 上继续提交
        CHECK(loader.try_submit(request(parent, 42)) == SnapshotLoadSubmit::accepted);
        const auto reused = completed(loader);
        CHECK(reused.requested_version == 42);
        CHECK(reused.report != nullptr && reused.report->outcome);
        CHECK(manager->current() == current);
    }

    // 2. 普通失败保留原始诊断且不改变 current
    {
        SnapshotLoader loader(*manager);
        CHECK(loader.try_submit(request(parent, 43)) == SnapshotLoadSubmit::accepted);
        CHECK(completed(loader).report != nullptr);

        CHECK(loader.try_submit(request(parent, 99)) == SnapshotLoadSubmit::accepted);
        const auto failed = completed(loader);
        CHECK(failed.requested_version == 99);
        CHECK(failed.report != nullptr && !failed.exception);
        CHECK(!failed.report->outcome);
        CHECK(!failed.report->outcome.error().context.empty());
        CHECK(manager->current() == current);
    }

    // 3. 非法读取预算在线程内作为普通 Reader 失败返回
    {
        SnapshotLoader loader(*manager);
        auto invalid = read_limits();
        invalid.documents.max_documents = 0;
        CHECK(loader.try_submit(
                  SnapshotLoadRequest{parent.root.string(), SnapshotVersion{42}, invalid})
              == SnapshotLoadSubmit::accepted);
        const auto limited = completed(loader);
        CHECK(limited.requested_version == 42);
        CHECK(limited.report != nullptr && !limited.exception);
        CHECK(!limited.report->outcome
              && limited.report->outcome.error().context == "reader.limits");
        CHECK(manager->current() == current);
    }

    // 4. 停止优先于忙；已接受任务仍完成并可取走，关闭后拒绝新任务且 join 幂等
    {
        SnapshotLoader loader(*manager);
        CHECK(loader.try_submit(request(parent, 43)) == SnapshotLoadSubmit::accepted);
        loader.request_stop();
        CHECK(loader.try_submit(request(parent, 42)) == SnapshotLoadSubmit::stopped);
        const auto drained = completed(loader);
        CHECK(drained.requested_version == 43);
        CHECK(drained.report != nullptr && drained.report->outcome);
        CHECK(loader.try_submit(request(parent, 42)) == SnapshotLoadSubmit::stopped);
        loader.join();
        loader.join();
        CHECK(loader.try_submit(request(parent, 42)) == SnapshotLoadSubmit::stopped);
    }

    // 5. 前一个 Loader 析构后可重新创建并加载；析构自动排空
    {
        {
            SnapshotLoader loader(*manager);
            CHECK(loader.try_submit(request(parent, 42)) == SnapshotLoadSubmit::accepted);
        }
        SnapshotLoader loader(*manager);
        CHECK(loader.try_submit(request(parent, 43)) == SnapshotLoadSubmit::accepted);
        const auto again = completed(loader);
        CHECK(again.requested_version == 43);
        CHECK(again.report != nullptr && again.report->outcome);
        CHECK(manager->current() == current);
        CHECK(manager->last_load() == again.report);
    }

    std::cout << "ok\n";
    return 0;
}
