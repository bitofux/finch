/*
 * PROJECT : FINCH
 * FILE    : test_manifest.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <array>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <finch/base/snapshot_version.hpp>
#include <finch/snapshot/manifest.hpp>

using finch::base::Result;
using finch::base::SnapshotVersion;
using finch::snapshot::Artifact;
using finch::snapshot::completion_marker;
using finch::snapshot::Manifest;
using finch::snapshot::ManifestLimits;
using finch::snapshot::parse_manifest;
using finch::snapshot::serialize_manifest;
using finch::snapshot::sha256_bytes;
using finch::snapshot::validate_manifest;
using finch::snapshot::verify_artifact;
using finch::snapshot::verify_completion;

namespace {
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();
const ManifestLimits limits{maximum, maximum, maximum};
const std::string xhash = "2d711642b726b04401627ca9fbac32f5c8530fb1903cc4db02258717921a4881";

Manifest sample() {
    Manifest m{SnapshotVersion{0},
        "test-1",
        {1, 1, 2, 1},
        {std::string(64, 'a'), std::string(64, 'b')},
        {2, 1, 4, 1, 1},
        {std::string(64, 'c'), std::string(64, 'd')},
        {}};
    for (auto &f : m.files) {
        f = {1, 1, xhash};
    }
    m.files[0].bytes = 64; // Finch 最小记录 32 头 + 4*8 字段长度
    m.files[1].bytes = 32 + 24;
    return m;
}

template <typename T>
bool fails(const Result<T> &result, std::string_view context) {
    return !result && result.error().context == context;
}
} // namespace

int main() {
    // 1. SHA-256 已知向量
    CHECK(sha256_bytes("").value()
          == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256_bytes("abc").value()
          == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256_bytes(std::string(1000000, 'a')).value()
          == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    // 2. 黄金文本：人工列出的字段顺序与头
    const std::string expected =
        "FINCH-SNAPSHOT 1\nI 0 test-1\nS 1 1 2 1 1 " + std::string(64, 'a') + " "
        + std::string(64, 'b') + "\nR 2 1 4 1 1 " + std::string(64, 'c') + " "
        + std::string(64, 'd') + "\nF documents.bin 1 64 " + xhash + "\nF offsets.bin 1 56 " + xhash
        + "\nF search-lexicon.txt 1 1 " + xhash + "\nF search-weights.txt 1 1 " + xhash
        + "\nF recommendation-dictionary.txt 1 1 " + xhash
        + "\nF recommendation-characters.txt 1 1 " + xhash + "\n";

    auto m = sample();
    auto serialized = serialize_manifest(m, limits);
    CHECK(serialized && serialized.value() == expected);

    // 3. 解析后重新序列化一致
    auto parsed = parse_manifest(expected, limits);
    CHECK(parsed);
    CHECK(serialize_manifest(parsed.value(), limits).value() == expected);

    // 4. 预算边界：等于上限合法，少一失败，为零报 limits
    {
        const std::uint64_t size = expected.size();
        CHECK(serialize_manifest(m, {size, 64, 124}).value() == expected);
        CHECK(fails(serialize_manifest(m, {size - 1, 64, 124}), "manifest.bytes"));
        CHECK(fails(parse_manifest(expected, {size - 1, 64, 124}), "manifest.bytes"));
        CHECK(fails(validate_manifest(m, {maximum, 63, maximum}), "manifest.file_bytes"));
        CHECK(fails(validate_manifest(m, {maximum, maximum, 123}), "manifest.total_bytes"));
        CHECK(fails(validate_manifest(m, {0, 1, 1}), "manifest.limits"));
        CHECK(fails(validate_manifest(m, {1, 0, 1}), "manifest.limits"));
        CHECK(fails(validate_manifest(m, {1, 1, 0}), "manifest.limits"));
        CHECK(fails(parse_manifest("", {0, 1, 1}), "manifest.limits"));
    }

    // 5. 构建版本与摘要格式
    {
        auto invalid = m;
        invalid.build_version = "../bad";
        CHECK(fails(validate_manifest(invalid, limits), "manifest.metadata"));
        invalid = m;
        invalid.build_version = std::string(129, 'a');
        CHECK(fails(validate_manifest(invalid, limits), "manifest.metadata"));
        invalid = m;
        invalid.build_version = std::string(128, 'a');
        CHECK(validate_manifest(invalid, limits));

        for (std::size_t i = 0; i < 10; ++i) {
            invalid = m;
            const std::array<std::string *, 10> hashes{{&invalid.search_provenance.input_sha256,
                &invalid.search_provenance.config_sha256,
                &invalid.recommendation_provenance.input_sha256,
                &invalid.recommendation_provenance.config_sha256,
                &invalid.files[0].sha256,
                &invalid.files[1].sha256,
                &invalid.files[2].sha256,
                &invalid.files[3].sha256,
                &invalid.files[4].sha256,
                &invalid.files[5].sha256}};
            *hashes[i] = std::string(64, 'A');
            CHECK(fails(validate_manifest(invalid, limits), "manifest.metadata"));
        }
    }

    // 6. 版本、统计、长度、溢出
    {
        auto invalid = m;
        for (std::size_t i = 0; i < 6; ++i) {
            invalid = m;
            invalid.files[i].format_version = 2;
            CHECK(fails(validate_manifest(invalid, limits), "manifest.version"));
        }

        invalid = m;
        invalid.search.terms = 2;
        CHECK(fails(validate_manifest(invalid, limits), "manifest.statistics"));
        invalid = m;
        invalid.search.postings = 3;
        CHECK(fails(validate_manifest(invalid, limits), "manifest.statistics"));
        invalid = m;
        invalid.search.documents = 0;
        CHECK(fails(validate_manifest(invalid, limits), "manifest.statistics"));
        invalid = m;
        invalid.recommendation.documents = 0;
        CHECK(fails(validate_manifest(invalid, limits), "manifest.statistics"));
        invalid = m;
        invalid.recommendation.characters = 0;
        CHECK(fails(validate_manifest(invalid, limits), "manifest.statistics"));
        invalid = m;
        invalid.recommendation.character_links = 0;
        CHECK(fails(validate_manifest(invalid, limits), "manifest.statistics"));
        invalid = m;
        invalid.search.documents = maximum;
        CHECK(fails(validate_manifest(invalid, limits), "manifest.overflow"));
        invalid = m;
        invalid.files[0].bytes = maximum;
        CHECK(fails(validate_manifest(invalid, limits), "manifest.overflow"));
        for (std::size_t i = 0; i < 6; ++i) {
            invalid = m;
            invalid.files[i].bytes = 0;
            CHECK(fails(validate_manifest(invalid, limits), "manifest.length"));
        }

        // 空集合仍须完整编码
        auto empty = m;
        empty.search = {};
        empty.recommendation = {};
        empty.files[0].bytes = 0;
        empty.files[1].bytes = 32;
        CHECK(parse_manifest(serialize_manifest(empty, limits).value(), limits));
        empty.search.documents = 2;
        empty.files[0].bytes = 128;
        empty.files[1].bytes = 80;
        CHECK(validate_manifest(empty, limits));
    }

    // 7. 全宽数值不损失精度
    {
        auto full = m;
        full.snapshot = SnapshotVersion{maximum};
        full.search.total_tokens = maximum;
        full.recommendation.documents = maximum;
        full.recommendation.total_tokens = maximum;
        const auto text = serialize_manifest(full, limits).value();
        CHECK(serialize_manifest(parse_manifest(text, limits).value(), limits).value() == text);
    }

    // 8. 截断、尾随、非法十进制、坏头
    {
        const auto bytes = serialize_manifest(m, limits).value();
        for (std::size_t n = 0; n < bytes.size(); ++n) {
            CHECK(!parse_manifest(std::string_view(bytes).substr(0, n), limits));
        }
        for (const auto &suffix : std::array<std::string, 4>{
                 {"\n", "F extra 1 1 " + xhash + "\n", " ", std::string(1, '\0')}}) {
            CHECK(!parse_manifest(bytes + suffix, limits));
        }
        for (const auto &token : std::array<std::string, 9>{{"00",
                 "+0",
                 "-0",
                 " 0",
                 "0 ",
                 "0\t",
                 "18446744073709551616",
                 "1e3",
                 std::string("0\0", 2)}}) {
            auto bad = bytes;
            bad.replace(bad.find("I 0") + 2, 1, token);
            CHECK(fails(parse_manifest(bad, limits), "manifest.syntax"));
        }
        auto bad = bytes;
        bad.replace(bad.find("SNAPSHOT 1") + 9, 1, "2");
        CHECK(fails(parse_manifest(bad, limits), "manifest.version"));
        bad = bytes;
        bad.replace(bad.find("F offsets.bin"), 13, "F ../evil.bin");
        CHECK(fails(parse_manifest(bad, limits), "manifest.syntax"));
        bad = bytes;
        bad.insert(bad.find('\n'), 1, '\r');
        CHECK(fails(parse_manifest(bad, limits), "manifest.syntax"));
    }

    // 9. verify_artifact 与 COMPLETE
    {
        auto copy = m;
        const std::array<std::string, 6> payloads{
            {std::string(64, 'a'), std::string(56, 'b'), "x", "x", "x", "x"}};
        for (std::size_t i = 0; i < 6; ++i) {
            copy.files[i].sha256 = sha256_bytes(payloads[i]).value();
        }
        for (std::size_t i = 0; i < 6; ++i) {
            const auto role = static_cast<Artifact>(i);
            CHECK(verify_artifact(copy, role, payloads[i], limits));
            auto changed = payloads[i];
            changed[0] = 'z';
            CHECK(fails(verify_artifact(copy, role, changed, limits), "manifest.checksum"));
            CHECK(fails(verify_artifact(copy, role, payloads[i] + "x", limits), "manifest.length"));
        }
        CHECK(fails(verify_artifact(copy, static_cast<Artifact>(6), "", limits), "manifest.role"));

        const auto bytes = serialize_manifest(copy, limits).value();
        const auto marker = completion_marker(bytes, limits);
        CHECK(
            marker && marker.value() == "FINCH-COMPLETE 1 0 " + sha256_bytes(bytes).value() + "\n");
        CHECK(verify_completion(bytes, marker.value(), limits));
        CHECK(
            fails(verify_completion(bytes, marker.value() + "\n", limits), "manifest.completion"));
        auto changed = bytes;
        changed.replace(changed.find("test-1"), 6, "test-2");
        CHECK(fails(verify_completion(changed, marker.value(), limits), "manifest.completion"));
        CHECK(fails(completion_marker("invalid", limits), "manifest.syntax"));
    }

    // 10. 解析结果拥有存储
    {
        auto owned = parse_manifest(std::string(expected), limits).value();
        auto copy = owned;
        copy.build_version = "other";
        CHECK(owned.build_version == "test-1");
    }

    std::cout << "ok\n";
    return 0;
}
