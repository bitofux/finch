/*
 * PROJECT : FINCH
 * FILE    : test_search_service.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 
 */

#include "../support/check.hpp"
#include "../support/cppjieba_fixture.hpp"
#include "finch/protocol/frame_decoder.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <variant>

#include <finch/service/search_task.hpp>
#include <finch/protocol/frame_codec.hpp>
#include <finch/base/document_id.hpp>
#include <finch/base/snapshot_version.hpp>
#include <finch/document/document.hpp>
#include <finch/index/inverted_index.hpp>
#include <finch/index/lexicon.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/service/search_service.hpp>
#include <finch/snapshot/manifest.hpp>
#include <finch/snapshot/writer.hpp>

using namespace finch::service;
using finch::base::DocumentId;
using finch::base::SnapshotVersion;
using finch::document::Document;
using finch::index::InvertedIndex;
using finch::index::IndexDocument;
using finch::index::RecommendationDictionary;
using finch::index::WeightedIndex;
using finch::snapshot::sha256_bytes;
using finch::snapshot::SnapshotLoadCompletion;
using finch::snapshot::SnapshotLoadSubmit;
using finch::snapshot::SnapshotMetadata;
using finch::snapshot::SnapshotPublishResult;
using finch::snapshot::SnapshotReadLimits;
using finch::snapshot::SnapshotReader;
using finch::snapshot::SnapshotWriteLimits;
using finch::snapshot::write_snapshot;
using finch::text::RecommendationFrequencies;
using finch::protocol::Frame;
using finch::protocol::MessageType;
using finch::protocol::ErrorStatus;

namespace {
namespace fs = std::filesystem;
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();

const SnapshotWriteLimits write_limits{
    {{10000, 100000}, 100, 1000000, 100000}, {10000, 1000000, 10000000}};

struct Fixture {
    std::vector<Document> records;
    WeightedIndex search;
    RecommendationDictionary recommendation;
};

Fixture make_fixture() {
    std::vector<Document> records{{DocumentId{0}, "a.txt", "甲", "blue red", std::string{"http://h/docs/a.txt"}},
        {DocumentId{7}, "b.txt", "乙", "red red blue", std::string{"https://example.com/7"}}};
    const std::vector<IndexDocument> input{{DocumentId{0}, {{{"blue", 1}, {"red", 1}}, 2}},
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
               / ("finch-service-test-"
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

// 写出一个指定版本与构建标签的合法快照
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

// 与服务内部一致的快照读取预算
SnapshotReadLimits read_limits() {
    constexpr std::uint64_t mib = 1024U * 1024U;
    const finch::index::LexiconLimits lexicon{10000000, 512 * mib, 4096, 1000000, 64 * mib};
    return {{{16 * mib, 64 * mib}, 10000, 512 * mib, 1 * mib},
        {65536, 512 * mib, 2048 * mib},
        {lexicon, 10000, 1000000, 100000000, 10000},
        {lexicon, 10000, 100000000, 1000000, 10000000}};
}

SearchServiceConfig base_config(const TempParent &parent) {
    SearchServiceConfig config;
    config.parent = parent.root.string();
    config.version = 42;
    return config;
}

SearchTask make_task(MessageType type,
    const std::string &body,
    std::size_t body_limit = finch::protocol::frame_max_body_bytes) {
    Frame source{type, 0, 9, body};
    auto created = SearchTask::create(source, body_limit);
    CHECK(std::holds_alternative<SearchTask>(created));
    return std::get<SearchTask>(std::move(created));
}

} // namespace

int main() {
    // 1. 配置校验失败，且先于快照装载
    {
        TempParent parent;
        auto expect_config_error = [&](SearchServiceConfig config) {
            auto result = SearchService::create(std::move(config));
            CHECK(!result && result.error().context == "service.config");
        };
        auto c = base_config(parent);
        c.parent.clear();
        expect_config_error(c);

        c = base_config(parent);
        c.tokenizer = "other";
        expect_config_error(c);

        c = base_config(parent);
        c.dictionary = "/tmp/dict";
        expect_config_error(c); // english 不接受中文资源

        c = base_config(parent);
        c.tokenizer = "cppjieba";
        c.dictionary = "/tmp/dict";
        expect_config_error(c); // 缺 model

        c = base_config(parent);
        c.query_bytes = 0;
        expect_config_error(c);
        c = base_config(parent);
        c.query_bytes = 65537;
        expect_config_error(c);
        c = base_config(parent);
        c.max_k = 101;
        expect_config_error(c);
        c = base_config(parent);
        c.work = 50000001;
        expect_config_error(c);
        c = base_config(parent);
        c.output_bytes = 0;
        expect_config_error(c);
        c = base_config(parent);
        c.snapshot_bytes = 0;
        expect_config_error(c);
        c = base_config(parent);
        c.resource_bytes = 16U * 1024U * 1024U + 1;
        expect_config_error(c);

        auto expect_cache_error = [&](SearchServiceConfig config) {
            auto result = SearchService::create(std::move(config));
            CHECK(!result && result.error().context == "service.cache_config");
        };
        c = base_config(parent);
        c.cache.capacity = 4097;
        expect_cache_error(c);
        c = base_config(parent);
        c.cache.bytes = 0;
        expect_cache_error(c);
        c = base_config(parent);
        c.cache.bytes = 64U * 1024U * 1024U + 1;
        expect_cache_error(c);
        c = base_config(parent);
        c.cache.max_value_bytes = 0;
        expect_cache_error(c);
        c = base_config(parent);
        c.cache.max_value_bytes = 1024U * 1024U + 1;
        expect_cache_error(c);
        c = base_config(parent);
        c.cache.bytes = 1024;
        c.cache.max_value_bytes = 2048;
        expect_cache_error(c);
    }

    // 2. 英文服务：装载快照与默认管线
    {
        TempParent parent;
        CHECK(publish(parent));
        auto created = SearchService::create(base_config(parent));
        CHECK(created);
        const auto &service = *created.value();
        CHECK(service.index_version() == 42);
        CHECK(service.current_snapshot()->manifest()->build_version == "test-build-1");
        CHECK(service.config().max_k == 100);
        CHECK(service.pipeline().analyze(
            "blue red", {{64, 64}, {64, 64, 64, 64}, {64, 64, 64, 64, 64, 64, 64}}));
    }

    // 3. 快照版本不符或不存在：返回失败
    {
        TempParent parent;
        CHECK(publish(parent));
        auto config = base_config(parent);
        config.version = 7;
        CHECK(!SearchService::create(config));
    }

    // 4. 停用词：可读则成功；不存在或含 ".." 则失败
    {
        TempParent parent;
        CHECK(publish(parent));
        const auto stop = parent.root / "stop.txt";
        {
            std::ofstream out(stop, std::ios::binary);
            out << "blue\n";
        }
        auto config = base_config(parent);
        config.stopwords = stop.string();
        CHECK(SearchService::create(config));

        auto missing = base_config(parent);
        missing.stopwords = (parent.root / "missing.txt").string();
        CHECK(!SearchService::create(missing));

        auto dotdot = base_config(parent);
        dotdot.stopwords = (parent.root / ".." / "stop.txt").string();
        auto r = SearchService::create(dotdot);
        CHECK(!r && r.error().context == "service.path");
    }

    // 5. CppJieba 服务：用合成资源成功；缺模型已在配置阶段拒绝
    {
        TempParent parent;
        CHECK(publish(parent));
        finch::test::CppJiebaFixture resources;
        auto config = base_config(parent);
        config.tokenizer = "cppjieba";
        config.dictionary = (resources.root / "dict").string();
        config.model = (resources.root / "hmm").string();
        config.user = (resources.root / "user").string();
        config.hmm = false;
        CHECK(SearchService::create(config));
    }

    // 6. SEARCH execute：成功 JSON、无末尾换行、未知词空结果、业务参数错误
    {
        TempParent parent;
        CHECK(publish(parent));
        auto created = SearchService::create(base_config(parent));
        CHECK(created);
        const auto &service = *created.value();

        auto task = make_task(MessageType::search_request, R"({"query":"blue"})");
        auto result = service.execute(task);
        CHECK(std::holds_alternative<std::string>(result));
        const auto &body = std::get<std::string>(result);
        CHECK(!body.empty() && body.back() == '}');
        CHECK(body.find("\"schema_version\":1") != std::string::npos);
        CHECK(body.find("\"command\":\"SEARCH\"") != std::string::npos);
        CHECK(body.find("\"snapshot_version\":\"42\"") != std::string::npos);
        CHECK(body.find("\"build_version\":\"test-build-1\"") != std::string::npos);
        CHECK(body.find("\"config_sha256\":") != std::string::npos);
        CHECK(body.find("\"mode\":\"or\"") != std::string::npos);
        CHECK(body.find("\"terms\":[{\"term\":\"blue\",\"tf\":1}]") != std::string::npos);
        CHECK(body.find("\"document_id\":\"7\"") != std::string::npos);
        CHECK(body.find("\"title\":\"乙\"") != std::string::npos);
        CHECK(body.find("\"url\":\"https://example.com/7\"") != std::string::npos);
        CHECK(body.find("\"html\":") != std::string::npos);
        CHECK(body.find("\"spans\":[") != std::string::npos);

        auto unknown = make_task(MessageType::search_request, R"({"query":"zzz"})");
        auto empty = service.execute(unknown);
        CHECK(std::holds_alternative<std::string>(empty));
        CHECK(std::get<std::string>(empty).find("\"results\":[]") != std::string::npos);

        auto bad = make_task(MessageType::search_request, R"({"query":""})");
        CHECK(service.execute(bad) == SearchServiceResult{ErrorStatus::invalid_request});
        auto dup = make_task(MessageType::search_request, R"({"query":"blue","query":"red"})");
        CHECK(service.execute(dup) == SearchServiceResult{ErrorStatus::invalid_request});
        auto badk = make_task(MessageType::search_request, R"({"query":"blue","top_k":0})");
        CHECK(service.execute(badk) == SearchServiceResult{ErrorStatus::invalid_request});
    }

    // 7. SUGGEST execute：原样键、规范化键、空键与含空白键
    {
        TempParent parent;
        CHECK(publish(parent));
        auto created = SearchService::create(base_config(parent));
        CHECK(created);
        const auto &service = *created.value();

        auto task = make_task(MessageType::suggest_request, R"({"key":"blue"})");
        auto result = service.execute(task);
        CHECK(std::holds_alternative<std::string>(result));
        const auto &body = std::get<std::string>(result);
        CHECK(body.find("\"command\":\"SUGGEST\"") != std::string::npos);
        CHECK(body.find("\"key\":\"blue\"") != std::string::npos);
        CHECK(body.find("\"normalized\":false") != std::string::npos);
        CHECK(body.find("\"term\":\"blue\"") != std::string::npos);

        auto normalized =
            make_task(MessageType::suggest_request, R"({"key":"BLUE","normalize_key":true})");
        auto normalized_result = service.execute(normalized);
        CHECK(std::holds_alternative<std::string>(normalized_result));
        CHECK(
            std::get<std::string>(normalized_result).find("\"key\":\"blue\"") != std::string::npos);
        CHECK(std::get<std::string>(normalized_result).find("\"normalized\":true")
              != std::string::npos);

        auto empty = make_task(MessageType::suggest_request, R"({"key":""})");
        CHECK(service.execute(empty) == SearchServiceResult{ErrorStatus::invalid_request});
        auto space = make_task(MessageType::suggest_request, R"({"key":"a b"})");
        CHECK(service.execute(space) == SearchServiceResult{ErrorStatus::invalid_request});
    }

    // 8. 预算：查询字节超限与输出字节超限都返回 resource_limit
    {
        TempParent parent;
        CHECK(publish(parent));

        auto small_query = base_config(parent);
        small_query.query_bytes = 3;
        auto query_service = SearchService::create(small_query);
        CHECK(query_service);
        auto query_task = make_task(MessageType::search_request, R"({"query":"blue"})");
        CHECK(query_service.value()->execute(query_task)
              == SearchServiceResult{ErrorStatus::resource_limit});

        auto small_output = base_config(parent);
        small_output.output_bytes = 32;
        auto output_service = SearchService::create(small_output);
        CHECK(output_service);
        auto output_task = make_task(MessageType::search_request, R"({"query":"blue"})");
        CHECK(output_service.value()->execute(output_task)
              == SearchServiceResult{ErrorStatus::resource_limit});
    }

    // 9. 缓存：默认关闭；启用后相同请求命中，参数与业务域隔离，错误不缓存
    {
        TempParent parent;
        CHECK(publish(parent));
        auto task = make_task(MessageType::search_request, R"({"query":"blue"})");

        auto disabled = SearchService::create(base_config(parent));
        CHECK(disabled);
        CacheObservation observation = CacheObservation::not_checked;
        std::optional<std::uint64_t> version;
        auto first = disabled.value()->execute(task, &observation, &version);
        CHECK(std::holds_alternative<std::string>(first));
        CHECK(observation == CacheObservation::disabled && version == 42);
        auto second = disabled.value()->execute(task);
        CHECK(std::holds_alternative<std::string>(second) && first == second);
        const auto off = disabled.value()->cache_stats();
        CHECK(off.hits == 0 && off.misses == 0 && off.entries == 0 && off.bytes == 0);

        auto config = base_config(parent);
        config.cache.capacity = 4;
        auto enabled = SearchService::create(config);
        CHECK(enabled);
        const auto &service = *enabled.value();
        observation = CacheObservation::not_checked;
        version.reset();
        auto miss = service.execute(task, &observation, &version);
        CHECK(std::holds_alternative<std::string>(miss));
        CHECK(observation == CacheObservation::miss && version == 42);
        auto stats = service.cache_stats();
        CHECK(stats.hits == 0 && stats.misses == 1 && stats.entries == 1 && stats.bytes > 0);

        observation = CacheObservation::not_checked;
        auto hit = service.execute(task, &observation);
        CHECK(std::holds_alternative<std::string>(hit) && hit == miss);
        CHECK(observation == CacheObservation::hit);
        stats = service.cache_stats();
        CHECK(stats.hits == 1 && stats.misses == 1 && stats.entries == 1);

        auto different = make_task(MessageType::search_request, R"({"query":"blue","top_k":1})");
        auto other = service.execute(different);
        CHECK(std::holds_alternative<std::string>(other));
        stats = service.cache_stats();
        CHECK(stats.hits == 1 && stats.misses == 2 && stats.entries == 2);

        auto suggest = make_task(MessageType::suggest_request, R"({"key":"blue"})");
        auto s1 = service.execute(suggest);
        CHECK(std::holds_alternative<std::string>(s1));
        stats = service.cache_stats();
        CHECK(stats.misses == 3 && stats.entries == 3);
        auto s2 = service.execute(suggest);
        CHECK(std::holds_alternative<std::string>(s2) && s2 == s1);
        stats = service.cache_stats();
        CHECK(stats.hits == 2 && stats.misses == 3 && stats.entries == 3);

        auto bad = make_task(MessageType::search_request, R"({"query":"blue","top_k":0})");
        observation = CacheObservation::hit;
        version.reset();
        CHECK(service.execute(bad, &observation, &version)
              == SearchServiceResult{ErrorStatus::invalid_request});
        CHECK(observation == CacheObservation::not_checked && version == 42);
        stats = service.cache_stats();
        CHECK(stats.hits == 2 && stats.misses == 3 && stats.entries == 3);

        // 有效输出上限由 config.output_bytes 与 task.body_limit() 取小值，不同上限不能共键
        auto bounded = service.execute(
            make_task(MessageType::search_request, R"({"query":"blue"})", 40), &observation);
        CHECK(bounded == SearchServiceResult{ErrorStatus::resource_limit});
        CHECK(observation == CacheObservation::miss);
        stats = service.cache_stats();
        CHECK(stats.hits == 2 && stats.misses == 4 && stats.entries == 3);

        auto cached_output = base_config(parent);
        cached_output.output_bytes = 32;
        cached_output.cache.capacity = 4;
        auto failing = SearchService::create(cached_output);
        CHECK(failing);
        CHECK(failing.value()->execute(task) == SearchServiceResult{ErrorStatus::resource_limit});
        const auto failed = failing.value()->cache_stats();
        CHECK(failed.misses == 1 && failed.entries == 0 && failed.bytes == 0);
    }

    // 10. 缓存键隔离版本与同版本不同清单；发布新快照后未命中，回滚旧句柄可命中
    {
        TempParent parent;
        CHECK(publish(parent));
        auto config = base_config(parent);
        config.cache.capacity = 8;
        auto created = SearchService::create(config);
        CHECK(created);
        auto &service = *created.value();
        const auto initial = service.current_snapshot();
        auto task = make_task(MessageType::search_request, R"({"query":"blue"})");
        auto before = service.execute(task);
        CHECK(std::holds_alternative<std::string>(before));
        CHECK(std::get<std::string>(before).find("\"snapshot_version\":\"42\"")
              != std::string::npos);
        CHECK(std::get<std::string>(before).find("\"build_version\":\"test-build-1\"")
              != std::string::npos);
        auto stats = service.cache_stats();
        CHECK(stats.misses == 1 && stats.entries == 1);

        TempParent same_version;
        CHECK(publish(same_version, 42, "test-build-2"));
        auto opened =
            SnapshotReader::open(same_version.root.string(), SnapshotVersion{42}, read_limits());
        CHECK(opened);
        auto candidate = std::make_shared<const SnapshotReader>(std::move(opened).value());
        CHECK(service.publish_candidate(candidate) == SnapshotPublishResult::published);
        CHECK(service.index_version() == 42);
        auto after = service.execute(task);
        CHECK(std::holds_alternative<std::string>(after));
        CHECK(std::get<std::string>(after).find("\"build_version\":\"test-build-2\"")
              != std::string::npos);
        stats = service.cache_stats();
        CHECK(stats.hits == 0 && stats.misses == 2 && stats.entries == 2);

        TempParent newer;
        CHECK(publish(newer, 43, "test-build-3"));
        auto opened_newer =
            SnapshotReader::open(newer.root.string(), SnapshotVersion{43}, read_limits());
        CHECK(opened_newer);
        auto candidate_newer =
            std::make_shared<const SnapshotReader>(std::move(opened_newer).value());
        CHECK(service.publish_candidate(candidate_newer) == SnapshotPublishResult::published);
        CHECK(service.index_version() == 43);
        auto v43 = service.execute(task);
        CHECK(std::holds_alternative<std::string>(v43));
        CHECK(std::get<std::string>(v43).find("\"snapshot_version\":\"43\"")
              != std::string::npos);
        stats = service.cache_stats();
        CHECK(stats.misses == 3 && stats.entries == 3);

        CHECK(service.publish_candidate(initial) == SnapshotPublishResult::published);
        CHECK(service.index_version() == 42);
        auto rolled_back = service.execute(task);
        CHECK(std::holds_alternative<std::string>(rolled_back) && rolled_back == before);
        stats = service.cache_stats();
        CHECK(stats.hits == 1 && stats.misses == 3 && stats.entries == 3);
    }

    // 11. G5 候选请求、相容检查、后台加载与停止
    {
        TempParent parent;
        CHECK(publish(parent, 42));
        CHECK(publish(parent, 43, "test-build-2"));
        CHECK(publish(parent, 44, "test-build-3", "different-search-config"));
        auto created = SearchService::create(base_config(parent));
        CHECK(created);
        auto &service = *created.value();
        CHECK(service.index_version() == 42);
        CHECK(!service.take_loaded_candidate());
        CHECK(!service.compatible(nullptr));

        const auto request43 = service.candidate_request(43);
        CHECK(request43);
        CHECK(request43.value().parent_path == parent.root.string());
        CHECK(request43.value().version == SnapshotVersion{43});
        CHECK(service.try_load_candidate(request43.value()) == SnapshotLoadSubmit::accepted);
        CHECK(service.try_load_candidate(request43.value()) == SnapshotLoadSubmit::busy);
        SnapshotLoadCompletion done;
        for (int i = 0; i < 5000; ++i) {
            if (auto result = service.take_loaded_candidate()) {
                done = std::move(*result);
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(done.requested_version == 43);
        CHECK(done.report && !done.exception && done.report->outcome);
        const auto candidate43 = done.report->outcome.value();
        CHECK(service.compatible(candidate43));
        CHECK(service.current_snapshot()->manifest()->snapshot == SnapshotVersion{42});

        const auto request44 = service.candidate_request(44);
        CHECK(request44);
        CHECK(service.try_load_candidate(request44.value()) == SnapshotLoadSubmit::accepted);
        SnapshotLoadCompletion incompatible;
        for (int i = 0; i < 5000; ++i) {
            if (auto result = service.take_loaded_candidate()) {
                incompatible = std::move(*result);
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(incompatible.report && incompatible.report->outcome);
        CHECK(!service.compatible(incompatible.report->outcome.value()));

        service.stop_loading();
        service.stop_loading();
        CHECK(service.try_load_candidate(request43.value()) == SnapshotLoadSubmit::stopped);
        CHECK(!service.take_loaded_candidate());
        CHECK(service.current_snapshot()->manifest()->snapshot == SnapshotVersion{42});
        const auto info = service.server_info();
        CHECK(info.find("\"snapshot_version\":\"42\"") != std::string::npos);
        CHECK(info.find("\"cache_enabled\":false") != std::string::npos);
    }

    std::cout << "ok\n";
    return 0;
}
