/*
 * PROJECT : FINCH
 * FILE    : test_snapshot_reloader.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-28
 * BRIEF   : 重新加载控制流程测试
 */

#include "../support/check.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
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
#include <finch/observability/logger.hpp>
#include <finch/server/online_server.hpp>
#include <finch/server/snapshot_reloader.hpp>
#include <finch/snapshot/manifest.hpp>
#include <finch/snapshot/writer.hpp>
#include <finch/text/term_frequency.hpp>

using namespace finch::server;
using finch::base::DocumentId;
using finch::base::SnapshotVersion;
using finch::document::Document;
using finch::index::IndexDocument;
using finch::index::InvertedIndex;
using finch::index::RecommendationDictionary;
using finch::index::WeightedIndex;
using finch::service::SearchService;
using finch::service::SearchServiceConfig;
using finch::snapshot::sha256_bytes;
using finch::snapshot::SnapshotMetadata;
using finch::snapshot::SnapshotWriteLimits;
using finch::snapshot::write_snapshot;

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
    std::vector<Document> records{
        {DocumentId{0}, "a.txt", "甲", "blue red", std::string{"http://h/docs/a.txt"}}};
    const std::vector<IndexDocument> input{
        {DocumentId{0}, {{{"blue", 1}, {"red", 1}}, 2}}};
    auto raw = InvertedIndex::build(
        input, {{1000, 10000, 1000, 1000, 10000}, 100, 10000, 100000, 100});
    CHECK(raw);
    auto weighted = WeightedIndex::build(std::move(raw).value(), {100, 1000, 10000});
    CHECK(weighted);
    const finch::text::RecommendationFrequencies frequencies{
        {{"blue", 2}, {"red", 8}}, 10, 5};
    auto rec = RecommendationDictionary::build(
        frequencies, {{1000, 10000, 1000, 1000, 10000}, 100, 100000, 1000, 10000});
    CHECK(rec);
    return {std::move(records), std::move(weighted).value(), std::move(rec).value()};
}

SnapshotMetadata metadata(std::uint64_t version,
    const std::string &build_version = "test-build-1",
    const std::string &search_config = "search-config") {
    return {SnapshotVersion{version},
        build_version,
        {sha256_bytes("search-input").value(), sha256_bytes(search_config).value()},
        {sha256_bytes("recommendation-input").value(),
            sha256_bytes("recommendation-config").value()}};
}

struct TempParent {
    fs::path root;

    TempParent() {
        root = fs::temp_directory_path()
               / ("finch-reloader-test-"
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

bool publish(TempParent &parent,
    std::uint64_t version = 42,
    const std::string &build_version = "test-build-1",
    const std::string &search_config = "search-config") {
    auto fixture = make_fixture();
    return static_cast<bool>(write_snapshot(parent.root.string(),
        fixture.records,
        fixture.search,
        fixture.recommendation,
        metadata(version, build_version, search_config),
        write_limits));
}

void write_control(const fs::path &path, const std::string &text) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << text;
    CHECK(static_cast<bool>(output));
}

std::uint64_t current_version(const OnlineServer &server) {
    return server.current_snapshot()->manifest()->snapshot.value();
}

// 推进 reloader 直到在途加载处理完毕
void settle(OnlineServer &server, SnapshotReloader &reloader) {
    for (int i = 0; i < 150; ++i) {
        reloader.poll();
        (void)server.run_once(0);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

std::string read_log(const fs::path &path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

std::size_t count(const std::string &text, const std::string &needle) {
    std::size_t total = 0;
    for (auto at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1)) {
        ++total;
    }
    return total;
}

} // namespace

int main() {
    TempParent parent;
    CHECK(publish(parent, 42));
    CHECK(publish(parent, 43, "test-build-2"));
    CHECK(publish(parent, 44, "test-build-3", "different-search-config"));
    const auto control = parent.root / "VERSION";
    const auto log_path = parent.root / "reload.jsonl";

    SearchServiceConfig service_config;
    service_config.parent = parent.root.string();
    service_config.version = 42;
    auto service = SearchService::create(service_config);
    CHECK(service);
    auto logger =
        finch::observability::Logger::create(finch::observability::Level::info, log_path.string());
    CHECK(logger);
    OnlineServerConfig server_config;
    server_config.workers = 1;
    auto created = OnlineServer::create(std::move(service.value()), server_config);
    CHECK(std::holds_alternative<std::unique_ptr<OnlineServer>>(created));
    auto server = std::move(std::get<std::unique_ptr<OnlineServer>>(created));
    SnapshotReloader reloader(*server, control.string(), logger.value().get());

    // 1. 控制文件缺失、空白、非规范十进制：保留旧版本，不提交加载
    reloader.request();
    for (const auto *bad : {"", "  \n", "043", "+43", "-1", "43x", "18446744073709551616"}) {
        write_control(control, bad);
        reloader.request();
    }
    settle(*server, reloader);
    CHECK(current_version(*server) == 42);
    CHECK(!server->take_loaded_snapshot());

    // 2. 目标就是当前版本：不加载
    write_control(control, "42\n");
    reloader.request();
    settle(*server, reloader);
    CHECK(current_version(*server) == 42);
    CHECK(!server->take_loaded_snapshot());

    // 3. 版本不存在：加载失败，保留旧版本，随后可继续加载
    write_control(control, "99");
    reloader.request();
    settle(*server, reloader);
    CHECK(current_version(*server) == 42);

    // 4. 配置摘要不相容：加载成功但不发布
    write_control(control, "44");
    reloader.request();
    settle(*server, reloader);
    CHECK(current_version(*server) == 42);

    // 5. 上一次加载未完成时再次请求：忙；完成后相容则发布（空白可被忽略）
    write_control(control, " 43 \n");
    reloader.request();
    reloader.request();
    settle(*server, reloader);
    CHECK(current_version(*server) == 43);

    // 6. 回退：显式回到旧版本同样走发布
    write_control(control, "42");
    reloader.request();
    settle(*server, reloader);
    CHECK(current_version(*server) == 42);

    // 7. 停止后请求被拒绝，当前版本不变
    CHECK(!server->stop());
    write_control(control, "43");
    reloader.request();
    reloader.poll();
    CHECK(current_version(*server) == 42);

    logger.value().reset();
    const auto text = read_log(log_path);
    CHECK(count(text, "\"event\":\"reload_started\"") == 4);
    CHECK(count(text, "\"event\":\"reload_published\"") == 2);
    CHECK(count(text, "\"event\":\"reload_unchanged\"") == 1);
    CHECK(count(text, "\"code\":\"reload_file\"") == 8);
    CHECK(count(text, "\"code\":\"reload_busy\"") == 1);
    CHECK(count(text, "\"code\":\"reload_load\"") == 1);
    CHECK(count(text, "\"code\":\"reload_incompatible\"") == 1);
    CHECK(count(text, "\"code\":\"queue_closed\"") == 1);

    std::cout << "ok\n";
    return 0;
}
