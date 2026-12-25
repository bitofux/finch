/*
 * PROJECT : FINCH
 * FILE    : test_writer.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <finch/document/document.hpp>
#include <finch/document/document_store.hpp>
#include <finch/index/inverted_index.hpp>
#include <finch/index/lexicon.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/snapshot/manifest.hpp>
#include <finch/snapshot/writer.hpp>

using finch::base::DocumentId;
using finch::base::Result;
using finch::base::SnapshotVersion;
using finch::document::Document;
using finch::index::InvertedIndex;
using finch::index::IndexDocument;
using finch::index::RecommendationDictionary;
using finch::index::RecommendationDictionaryLimits;
using finch::index::WeightedIndex;
using finch::snapshot::ManifestLimits;
using finch::snapshot::parse_manifest;
using finch::snapshot::Provenance;
using finch::snapshot::PublicationDurability;
using finch::snapshot::PublishedSnapshot;
using finch::snapshot::sha256_bytes;
using finch::snapshot::SnapshotMetadata;
using finch::snapshot::SnapshotWriteLimits;
using finch::snapshot::verify_artifact;
using finch::snapshot::verify_completion;
using finch::snapshot::write_snapshot;
using finch::text::DocumentTermFrequencies;
using finch::text::RecommendationFrequencies;

namespace {
namespace fs = std::filesystem;
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();

const SnapshotWriteLimits generous{
    {{10000, 100000}, 100, 1000000, 100000}, {10000, 1000000, 10000000}};

std::string read_all(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

struct Fixture {
    std::vector<Document> records;
    WeightedIndex search;
    RecommendationDictionary recommendation;
};

// 构造三篇文档（含空文档与最大 ID）及其搜索索引、推荐词典
Fixture make_fixture() {
    std::vector<Document> records{
        {DocumentId{maximum}, "last.txt", "末篇", "blue red", std::nullopt},
        {DocumentId{0}, "empty.txt", "", "", std::nullopt},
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

// 在临时目录中创建唯一父目录，析构时删除
struct TempParent {
    fs::path root;

    TempParent() {
        root = fs::temp_directory_path()
               / ("finch-writer-test-"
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
} // namespace

int main() {
    auto fixture = make_fixture();

    // 1. 成功发布：八个文件齐全，manifest 与 COMPLETE 可读可校验
    {
        TempParent parent;
        auto published = write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(42),
            generous);
        CHECK(published);
        CHECK(published.value().durability == PublicationDurability::synced);
        CHECK(published.value().system_errno == 0);

        const auto version_dir = parent.root / "42";
        CHECK(fs::is_directory(version_dir));

        std::vector<std::string> names;
        for (const auto &entry : fs::directory_iterator(version_dir)) {
            names.push_back(entry.path().filename().string());
        }
        std::sort(names.begin(), names.end());
        CHECK(names.size() == 8);
        CHECK(names[0] == "COMPLETE");
        CHECK(names[1] == "documents.bin");
        CHECK(names[2] == "manifest.txt");
        CHECK(names[3] == "offsets.bin");
        CHECK(names[4] == "recommendation-characters.txt");
        CHECK(names[5] == "recommendation-dictionary.txt");
        CHECK(names[6] == "search-lexicon.txt");
        CHECK(names[7] == "search-weights.txt");

        // 父目录里没有残留的临时目录
        std::size_t entries = 0;
        for (const auto &entry : fs::directory_iterator(parent.root)) {
            (void)entry;
            ++entries;
        }
        CHECK(entries == 1);

        // manifest 可解析，各 payload 哈希与 COMPLETE 正确
        const auto manifest_bytes = read_all(version_dir / "manifest.txt");
        auto manifest = parse_manifest(manifest_bytes, generous.manifest);
        CHECK(manifest);
        CHECK(manifest.value().snapshot == SnapshotVersion{42});
        CHECK(manifest.value().build_version == "test-build-1");
        CHECK(manifest.value().search.documents == 3);
        CHECK(manifest.value().recommendation.documents == 5);

        const auto marker = read_all(version_dir / "COMPLETE");
        CHECK(verify_completion(manifest_bytes, marker, generous.manifest));

        const std::array<const char *, 6> payload_names{{"documents.bin",
            "offsets.bin",
            "search-lexicon.txt",
            "search-weights.txt",
            "recommendation-dictionary.txt",
            "recommendation-characters.txt"}};
        for (std::size_t i = 0; i < 6; ++i) {
            const auto bytes = read_all(version_dir / payload_names[i]);
            CHECK(verify_artifact(manifest.value(),
                static_cast<finch::snapshot::Artifact>(i),
                bytes,
                generous.manifest));
        }

        // 文本格式头
        CHECK(read_all(version_dir / "search-lexicon.txt").rfind("FINCH-LEXICON 1\n", 0) == 0);
        CHECK(read_all(version_dir / "search-weights.txt").rfind("FINCH-WEIGHTS 1 1\n", 0) == 0);
        CHECK(read_all(version_dir / "recommendation-dictionary.txt")
                  .rfind("FINCH-RECOMMENDATION 1\n", 0)
              == 0);
        CHECK(
            read_all(version_dir / "recommendation-characters.txt").rfind("FINCH-CHARACTERS 1\n", 0)
            == 0);
        CHECK(read_all(version_dir / "documents.bin").rfind("FNDR", 0) == 0);
        CHECK(read_all(version_dir / "offsets.bin").rfind("FNDI", 0) == 0);
        CHECK(manifest_bytes.rfind("FINCH-SNAPSHOT 1\n", 0) == 0);
    }

    // 2. 同一版本已存在时拒绝覆盖，且不生成临时目录
    {
        TempParent parent;
        auto first = write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(1),
            generous);
        CHECK(first);

        auto second = write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(1),
            generous);
        CHECK(!second && second.error().context == "writer.exists");

        // 目标位置是普通文件而非目录时同样拒绝
        fs::create_directories(parent.root / "2");
        fs::remove(parent.root / "2");
        std::ofstream(parent.root / "2").put('x');
        auto third = write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(2),
            generous);
        CHECK(!third && third.error().context == "writer.exists");
    }

    // 3. 版本 0 与 UINT64_MAX 合法
    {
        TempParent parent;
        CHECK(write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(0),
            generous));
        CHECK(fs::is_directory(parent.root / "0"));
        CHECK(write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(maximum),
            generous));
        CHECK(fs::is_directory(parent.root / std::to_string(maximum)));
    }

    // 4. 输入校验失败时不创建正式目录
    {
        TempParent parent;

        // 记录与搜索索引身份不一致
        auto mismatched = fixture.records;
        mismatched[0].id_ = DocumentId{99};
        auto bad_identity = write_snapshot(parent.root.string(),
            mismatched,
            fixture.search,
            fixture.recommendation,
            metadata(3),
            generous);
        CHECK(!bad_identity && bad_identity.error().context == "writer.identity");
        CHECK(!fs::exists(parent.root / "3"));

        // 记录数少于搜索索引
        auto fewer = fixture.records;
        fewer.pop_back();
        auto bad_count = write_snapshot(parent.root.string(),
            fewer,
            fixture.search,
            fixture.recommendation,
            metadata(3),
            generous);
        CHECK(!bad_count && bad_count.error().context == "writer.documents");
        CHECK(!fs::exists(parent.root / "3"));

        // 预算为 0
        auto zero_limits = generous;
        zero_limits.manifest.max_total_file_bytes = 0;
        auto bad_limits = write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(3),
            zero_limits);
        CHECK(!bad_limits && bad_limits.error().context == "writer.limits");
        CHECK(!fs::exists(parent.root / "3"));

        // 路径含 ..
        auto bad_path = write_snapshot(parent.root.string() + "/../x",
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(3),
            generous);
        CHECK(!bad_path && bad_path.error().context == "writer.path");

        // 总字节预算过小
        auto tiny = generous;
        tiny.manifest.max_total_file_bytes = 10;
        auto bad_total = write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(3),
            tiny);
        CHECK(!bad_total
              && (bad_total.error().context == "writer.bytes"
                  || bad_total.error().context == "manifest.total_bytes"
                  || bad_total.error().context == "manifest.file_bytes"));
        CHECK(!fs::exists(parent.root / "3"));
    }

    std::cout << "ok\n";
    return 0;
}
