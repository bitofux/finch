/*
 * PROJECT : FINCH
 * FILE    : test_reader.cc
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

#include <finch/base/document_id.hpp>
#include <finch/base/snapshot_version.hpp>
#include <finch/document/document.hpp>
#include <finch/index/inverted_index.hpp>
#include <finch/index/lexicon.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/snapshot/manifest.hpp>
#include <finch/snapshot/reader.hpp>
#include <finch/snapshot/writer.hpp>

using finch::base::DocumentId;
using finch::base::Result;
using finch::base::SnapshotVersion;
using finch::document::Document;
using finch::index::InvertedIndex;
using finch::index::IndexDocument;
using finch::index::RecommendationDictionary;
using finch::index::WeightedIndex;
using finch::snapshot::parse_manifest;
using finch::snapshot::sha256_bytes;
using finch::snapshot::SnapshotMetadata;
using finch::snapshot::SnapshotReadLimits;
using finch::snapshot::SnapshotReader;
using finch::snapshot::SnapshotWriteLimits;
using finch::snapshot::write_snapshot;
using finch::text::DocumentTermFrequencies;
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

std::string read_all(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_all(const fs::path &path, const std::string &bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

struct Fixture {
    std::vector<Document> records;
    WeightedIndex search;
    RecommendationDictionary recommendation;
};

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

struct TempParent {
    fs::path root;

    TempParent() {
        root = fs::temp_directory_path()
               / ("finch-reader-test-"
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

bool fails(const Result<SnapshotReader> &result, std::string_view context) {
    return !result && result.error().context == context;
}
} // namespace

int main() {
    auto fixture = make_fixture();

    // 1. 写出后读回：清单、文档、搜索索引、推荐词典一致
    {
        TempParent parent;
        auto published = write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(42),
            write_limits);
        CHECK(published);

        auto opened =
            SnapshotReader::open(parent.root.string(), SnapshotVersion{42}, read_limits());
        CHECK(opened);
        const auto &reader = opened.value();

        // 清单
        CHECK(reader.manifest() != nullptr);
        CHECK(reader.manifest()->snapshot == SnapshotVersion{42});
        CHECK(reader.manifest()->build_version == "test-build-1");
        CHECK(reader.manifest()->search.documents == 3);
        CHECK(reader.manifest()->search.terms == 2);
        CHECK(reader.manifest()->search.total_tokens == 5);
        CHECK(reader.manifest()->search.postings == 4);
        CHECK(reader.manifest()->recommendation.documents == 5);
        CHECK(reader.manifest()->recommendation.terms == 2);
        CHECK(reader.manifest()->recommendation.total_tokens == 10);
        CHECK(reader.manifest()->recommendation.characters == 6);
        CHECK(reader.manifest()->recommendation.character_links == 7);

        // 文档：按 DocumentId 升序，0、7、maximum，字段与写出时一致
        const auto *documents = reader.documents();
        CHECK(documents != nullptr && documents->size() == 3);
        CHECK((*documents)[0].id_ == DocumentId{0});
        CHECK((*documents)[0].title_.empty() && (*documents)[0].content_.empty());
        CHECK((*documents)[1].id_ == DocumentId{7});
        CHECK((*documents)[1].source_ == "orig.txt");
        CHECK((*documents)[1].title_ == "原创标题");
        CHECK((*documents)[1].content_ == "red red blue");
        CHECK((*documents)[1].url_ && *(*documents)[1].url_ == "https://example.com/7");
        CHECK((*documents)[2].id_ == DocumentId{maximum});
        CHECK((*documents)[2].title_ == "末篇");
        CHECK(!(*documents)[2].url_.has_value());

        // document(id) 查找
        const auto *found = reader.document(DocumentId{7});
        CHECK(found != nullptr && found->title_ == "原创标题");
        CHECK(reader.document(DocumentId{0}) != nullptr);
        CHECK(reader.document(DocumentId{99}) == nullptr);

        // 搜索部件
        const auto *search = reader.search();
        CHECK(search != nullptr);
        const auto &raw = search->raw_index();
        CHECK(raw.statistics().documents == 3);
        CHECK(raw.statistics().total_tokens == 5);
        CHECK(raw.statistics().total_postings == 4);
        CHECK(raw.lexicon().terms() == (std::vector<std::string>{"blue", "red"}));
        const auto red = raw.lexicon().find("red");
        CHECK(red.has_value());
        CHECK(raw.document_frequency(*red) == 2);
        CHECK(search->inverse_document_frequency(*red).has_value());
        CHECK(search->weights(*red) != nullptr && search->weights(*red)->size() == 2);
        CHECK(search->document_norm(DocumentId{0}) == 0.0);
        CHECK(search->document_norm(DocumentId{7}).has_value());

        // 推荐部件
        const auto *recommendation = reader.recommendation();
        CHECK(recommendation != nullptr);
        CHECK(recommendation->documents() == 5);
        CHECK(recommendation->total_tokens() == 10);
        CHECK(recommendation->lexicon().terms() == (std::vector<std::string>{"blue", "red"}));
        const auto blue = recommendation->lexicon().find("blue");
        CHECK(blue.has_value());
        CHECK(recommendation->frequency(*blue) == 2);
        CHECK(recommendation->characters().size() == 6);
    }

    // 2. 预算为 0 → reader.limits
    {
        TempParent parent;
        CHECK(write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(1),
            write_limits));
        auto limits = read_limits();
        limits.manifest.max_manifest_bytes = 0;
        CHECK(fails(SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, limits),
            "reader.limits"));
        limits = read_limits();
        limits.search.max_documents = 0;
        CHECK(fails(SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, limits),
            "reader.limits"));
    }

    // 3. 版本不存在 / 版本号不符
    {
        TempParent parent;
        CHECK(write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(5),
            write_limits));

        // 期望 6 但目录不存在
        CHECK(fails(SnapshotReader::open(parent.root.string(), SnapshotVersion{6}, read_limits()),
            "reader.open"));

        // 目录改名为 7，但 manifest 里版本是 5
        fs::rename(parent.root / "5", parent.root / "7");
        CHECK(fails(SnapshotReader::open(parent.root.string(), SnapshotVersion{7}, read_limits()),
            "reader.version"));
    }

    // 4. 目录和文件损坏：多文件、缺文件、重复、篡改
    {
        TempParent parent;
        CHECK(write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(1),
            write_limits));
        const auto dir = parent.root / "1";
        const auto original_manifest = read_all(dir / "manifest.txt");
        const auto original_complete = read_all(dir / "COMPLETE");
        const auto original_lexicon = read_all(dir / "search-lexicon.txt");
        const auto original_weights = read_all(dir / "search-weights.txt");
        const auto original_dictionary = read_all(dir / "recommendation-dictionary.txt");
        const auto original_documents = read_all(dir / "documents.bin");

        // 多一个文件
        write_all(dir / "extra", "x");
        CHECK(!SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, read_limits()));
        fs::remove(dir / "extra");
        CHECK(SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, read_limits()));

        // 缺一个文件
        fs::remove(dir / "COMPLETE");
        CHECK(!SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, read_limits()));
        write_all(dir / "COMPLETE", original_complete);

        // 子目录伪装
        fs::create_directories(dir / "sub");
        CHECK(!SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, read_limits()));
        fs::remove(dir / "sub");

        // 篡改 manifest.txt 一个字节 → COMPLETE 不再匹配
        auto changed_manifest = original_manifest;
        changed_manifest[0] = static_cast<char>(changed_manifest[0] ^ 1);
        write_all(dir / "manifest.txt", changed_manifest);
        CHECK(!SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, read_limits()));
        write_all(dir / "manifest.txt", original_manifest);

        // 篡改 COMPLETE
        write_all(dir / "COMPLETE", original_complete + "x");
        CHECK(!SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, read_limits()));
        write_all(dir / "COMPLETE", original_complete);

        // 篡改 payload → SHA-256 不符
        auto changed_lexicon = original_lexicon;
        changed_lexicon[0] = 'X';
        write_all(dir / "search-lexicon.txt", changed_lexicon);
        CHECK(!SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, read_limits()));
        write_all(dir / "search-lexicon.txt", original_lexicon);

        // 篡改权重（让文件大小不变）
        auto changed_weights = original_weights;
        changed_weights[changed_weights.size() - 2] = '0';
        write_all(dir / "search-weights.txt", changed_weights);
        CHECK(!SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, read_limits()));
        write_all(dir / "search-weights.txt", original_weights);

        // 篡改推荐词典
        auto changed_dictionary = original_dictionary;
        changed_dictionary[changed_dictionary.size() - 2] = '0';
        write_all(dir / "recommendation-dictionary.txt", changed_dictionary);
        CHECK(!SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, read_limits()));
        write_all(dir / "recommendation-dictionary.txt", original_dictionary);

        // 篡改文档记录字节
        auto changed_documents = original_documents;
        changed_documents[0] = 'X';
        write_all(dir / "documents.bin", changed_documents);
        CHECK(!SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, read_limits()));
        write_all(dir / "documents.bin", original_documents);

        // 恢复后仍可正常打开
        CHECK(SnapshotReader::open(parent.root.string(), SnapshotVersion{1}, read_limits()));
    }

    // 5. 移动语义：移动后源为空，getter 返回 nullptr
    {
        TempParent parent;
        CHECK(write_snapshot(parent.root.string(),
            fixture.records,
            fixture.search,
            fixture.recommendation,
            metadata(3),
            write_limits));
        auto opened = SnapshotReader::open(parent.root.string(), SnapshotVersion{3}, read_limits());
        CHECK(opened);
        auto moved = std::move(opened).value();
        CHECK(moved.manifest() != nullptr);
        auto destination = std::move(moved);
        CHECK(moved.manifest() == nullptr);
        CHECK(moved.search() == nullptr);
        CHECK(moved.recommendation() == nullptr);
        CHECK(moved.documents() == nullptr);
        CHECK(moved.document(DocumentId{0}) == nullptr);
        CHECK(destination.manifest() != nullptr);
        CHECK(destination.document(DocumentId{7}) != nullptr);
    }

    std::cout << "ok\n";
    return 0;
}
