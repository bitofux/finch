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

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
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
using finch::snapshot::SnapshotMetadata;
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
    std::vector<Document> records{{DocumentId{0}, "a.txt", "甲", "blue red", std::nullopt},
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

// 写出一个版本42的合法快照
bool publish(TempParent &parent, std::uint64_t version = 42) {
    auto fixture = make_fixture();
    return static_cast<bool>(write_snapshot(parent.root.string(),
        fixture.records,
        fixture.search,
        fixture.recommendation,
        metadata(version),
        write_limits));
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
    }

    // 2. 英文服务：装载快照与默认管线
    {
        TempParent parent;
        CHECK(publish(parent));
        auto created = SearchService::create(base_config(parent));
        CHECK(created);
        const auto &service = *created.value();
        CHECK(service.index_version() == 42);
        CHECK(service.snapshot().manifest()->build_version == "test-build-1");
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

    std::cout << "ok\n";
    return 0;
}
