/*
 * PROJECT : FINCH
 * FILE    : test_manager.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-28
 * BRIEF   : 当前快照、同步加载与显式发布测试
 */

#include "support/check.hpp"

#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/snapshot_version.hpp>
#include <finch/document/document.hpp>
#include <finch/index/inverted_index.hpp>
#include <finch/index/lexicon.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/snapshot/manager.hpp>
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
using finch::snapshot::SnapshotHandle;
using finch::snapshot::SnapshotManager;
using finch::snapshot::SnapshotMetadata;
using finch::snapshot::SnapshotPublishResult;
using finch::snapshot::SnapshotReadLimits;
using finch::snapshot::SnapshotReader;
using finch::snapshot::SnapshotWriteLimits;
using finch::snapshot::write_snapshot;
using finch::text::RecommendationFrequencies;

namespace {
namespace fs = std::filesystem;
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();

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
               / ("finch-manager-test-"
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

} // namespace

int main() {
    const auto fixture = make_fixture();
    TempParent parent;
    publish(parent, fixture, 42);
    publish(parent, fixture, 43);

    // 1. 初始加载成功，current 与 last_load 指向同一完整快照
    auto manager = SnapshotManager::open(parent.root.string(), SnapshotVersion{42}, read_limits());
    CHECK(manager);
    const auto initial_handle = manager.value()->current();
    CHECK(initial_handle != nullptr);
    CHECK(initial_handle->manifest() != nullptr);
    CHECK(initial_handle->manifest()->snapshot == SnapshotVersion{42});
    const auto initial_report = manager.value()->last_load();
    CHECK(initial_report != nullptr);
    CHECK(initial_report->requested_version == 42);
    CHECK(initial_report->outcome);
    CHECK(initial_report->outcome.value() == initial_handle);

    // 2. 同步加载候选不替换 current，但替换最后加载报告
    const auto loaded =
        manager.value()->load_candidate(parent.root.string(), SnapshotVersion{43}, read_limits());
    CHECK(loaded != nullptr);
    CHECK(loaded->requested_version == 43);
    CHECK(loaded->outcome);
    CHECK(manager.value()->current()->manifest()->snapshot == SnapshotVersion{42});
    CHECK(manager.value()->last_load() == loaded);
    CHECK(initial_report->requested_version == 42);

    // 3. 显式发布切换 current；旧句柄继续拥有旧快照
    const SnapshotHandle candidate = loaded->outcome.value();
    CHECK(manager.value()->publish_candidate(candidate) == SnapshotPublishResult::published);
    CHECK(manager.value()->current()->manifest()->snapshot == SnapshotVersion{43});
    CHECK(manager.value()->last_load() == loaded);
    CHECK(candidate->manifest()->snapshot == SnapshotVersion{43});
    CHECK(initial_handle->manifest()->snapshot == SnapshotVersion{42});

    // 4. 同一对象重复发布为 unchanged；空句柄与移空 Reader 拒绝且不切换
    CHECK(manager.value()->publish_candidate(candidate) == SnapshotPublishResult::unchanged);
    CHECK(manager.value()->publish_candidate(SnapshotHandle{})
        == SnapshotPublishResult::invalid_candidate);
    auto reopened = SnapshotReader::open(parent.root.string(), SnapshotVersion{42}, read_limits());
    CHECK(reopened);
    auto movable = std::make_shared<SnapshotReader>(std::move(reopened).value());
    SnapshotReader drained(std::move(*movable));
    CHECK(manager.value()->publish_candidate(movable)
        == SnapshotPublishResult::invalid_candidate);
    CHECK(manager.value()->current()->manifest()->snapshot == SnapshotVersion{43});

    // 5. 加载失败保留 current，报告保留请求版本与原始诊断
    const auto failed =
        manager.value()->load_candidate(parent.root.string(), SnapshotVersion{99}, read_limits());
    CHECK(failed != nullptr);
    CHECK(failed->requested_version == 99);
    CHECK(!failed->outcome);
    CHECK(!failed->outcome.error().context.empty());
    CHECK(manager.value()->current()->manifest()->snapshot == SnapshotVersion{43});
    CHECK(manager.value()->last_load() == failed);

    // 6. 回滚到旧句柄仍合法，不按版本数值判断新旧
    CHECK(manager.value()->publish_candidate(initial_handle)
        == SnapshotPublishResult::published);
    CHECK(manager.value()->current()->manifest()->snapshot == SnapshotVersion{42});

    // 7. 初始加载失败不返回部分管理器
    auto missing =
        SnapshotManager::open(parent.root.string(), SnapshotVersion{99}, read_limits());
    CHECK(!missing);
    CHECK(!missing.error().context.empty());

    // 8. 外部句柄在管理器销毁后仍有效
    SnapshotHandle survivor;
    {
        auto scoped =
            SnapshotManager::open(parent.root.string(), SnapshotVersion{42}, read_limits());
        CHECK(scoped);
        survivor = scoped.value()->current();
    }
    CHECK(survivor != nullptr);
    CHECK(survivor->manifest()->snapshot == SnapshotVersion{42});

    // 9. 在线服务要求每篇文档带链接：nullopt 与空串都拒绝；热加载拒绝后保留当前快照
    {
        for (const auto &bad : {std::optional<std::string>{}, std::optional<std::string>{""}}) {
            auto broken = make_fixture();
            broken.records[1].url_ = bad;
            TempParent bad_parent;
            publish(bad_parent, broken, 50);
            publish(bad_parent, fixture, 51);

            auto rejected =
                SnapshotManager::open(bad_parent.root.string(), SnapshotVersion{50}, read_limits());
            CHECK(!rejected);
            CHECK(rejected.error().context == "snapshot.document_url");
            CHECK(rejected.error().message.find("empty.txt") != std::string::npos);

            auto good =
                SnapshotManager::open(bad_parent.root.string(), SnapshotVersion{51}, read_limits());
            CHECK(good);
            const auto before = good.value()->current();
            const auto report = good.value()->load_candidate(
                bad_parent.root.string(), SnapshotVersion{50}, read_limits());
            CHECK(report != nullptr && !report->outcome);
            CHECK(report->outcome.error().context == "snapshot.document_url");
            CHECK(good.value()->current() == before);
        }
    }

    std::cout << "ok\n";
    return 0;
}
