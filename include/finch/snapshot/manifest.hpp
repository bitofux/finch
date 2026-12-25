/*
 * PROJECT : FINCH
 * FILE    : manifest.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 快照清单 
 */

#ifndef MANIFEST_HPP
#define MANIFEST_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include <finch/base/result.hpp>
#include <finch/base/snapshot_version.hpp>

namespace finch::snapshot {

/**
 * manifest 格式版本，独立于快照版本和 payload 版本。
 */
inline constexpr std::uint32_t manifest_format_version = 1;

/**
 * 六个 payload 文件的固定角色，顺序与 artifact_layout 一致。
 */
enum class Artifact : std::size_t {
    documents,                 // documents.bin
    offsets,                   // offsets.bin
    search_lexicon,            // search-lexicon.txt
    search_weights,            // search-weights.txt
    recommendation_dictionary, // recommendation-dictionary.txt
    recommendation_characters  // recommendation-characters.txt
};

/**
 * 固定文件名与当前 payload 格式版本。
 */
struct FileLayout final {
    std::string_view name; // 固定 ASCII 文件名
    std::uint32_t version; // 该 payload 当前支持的格式版本
};

/**
 * 六个 payload 必须齐全，顺序固定为角色顺序。
 */
inline constexpr std::array<FileLayout, 6> artifact_layout{{{"documents.bin", 1},
    {"offsets.bin", 1},
    {"search-lexicon.txt", 1},
    {"search-weights.txt", 1},
    {"recommendation-dictionary.txt", 1},
    {"recommendation-characters.txt", 1}}};

/**
 * manifest 的三项预算，均须为正数，等于上限合法。
 */
struct ManifestLimits final {
    std::uint64_t max_manifest_bytes = 0;   // 完整 manifest 的字节上限
    std::uint64_t max_file_bytes = 0;       // 单个 payload 的字节上限
    std::uint64_t max_total_file_bytes = 0; // 六个 payload 的总字节上限，不含 manifest 和 COMPLETE
};

/**
 * 一个分支的输入与配置摘要声明。
 */
struct Provenance final {
    std::string input_sha256;  // 输入集合规范描述的 64 位小写 hex SHA-256
    std::string config_sha256; // 该支配置/资源规范描述的 64 位小写 hex SHA-256
};

/**
 * 搜索分支的统计摘要。
 */
struct SearchSummary final {
    std::uint64_t documents = 0;    // N，含显式选入的空文档
    std::uint64_t terms = 0;        // 搜索词表条数
    std::uint64_t total_tokens = 0; // 整数 TF 总和
    std::uint64_t postings = 0;     // 唯一词-文档关系数，等于各词 DF 之和
};

/**
 * 推荐分支的统计摘要。
 */
struct RecommendationSummary final {
    std::uint64_t documents = 0;       // 交付次数
    std::uint64_t terms = 0;           // 推荐词表条数
    std::uint64_t total_tokens = 0;    // 累计出现次数
    std::uint64_t characters = 0;      // 不同 Unicode 标量数
    std::uint64_t character_links = 0; // 唯一（标量, TermId）关系数
};

/**
 * 一个 payload 的声明：格式版本、字节数和 SHA-256。
 */
struct FileDigest final {
    std::uint32_t format_version = 1; // payload 格式版本
    std::uint64_t bytes = 0;          // 完整字节数
    std::string sha256;               // 64 位小写 hex SHA-256
};

/**
 * 可修改的清单值；每次消费前都要重新完整验证。
 */
struct Manifest final {
    finch::base::SnapshotVersion snapshot; // 快照版本号
    std::string build_version;             // 1–128 字节 ASCII [A-Za-z0-9._+-]
    SearchSummary search;                  // 搜索分支统计
    Provenance search_provenance;          // 搜索分支输入/配置摘要
    RecommendationSummary recommendation;  // 推荐分支统计
    Provenance recommendation_provenance;  // 推荐分支输入/配置摘要
    std::array<FileDigest, 6> files;       // 按 artifact_layout 顺序的六个文件声明
};

/**
 * 验证清单元数据，不访问文件、不证明 payload 语义。
 */
[[nodiscard]] base::Result<void> validate_manifest(
    const Manifest &manifest, const ManifestLimits &limits);

/**
 * 验证后生成规范 manifest 文本，失败时不返回部分输出。
 */
[[nodiscard]] base::Result<std::string> serialize_manifest(
    const Manifest &manifest, const ManifestLimits &limits);

/**
 * 解析恰好一份规范 manifest，返回独立拥有的清单。
 */
[[nodiscard]] base::Result<Manifest> parse_manifest(
    std::string_view bytes, const ManifestLimits &limits);

/**
 * 对同步借用的完整内存字节计算标准 SHA-256，不访问文件。
 */
[[nodiscard]] base::Result<std::string> sha256_bytes(std::string_view bytes);

/**
 * 验证完整 manifest 后，核对一个角色 payload 的长度和 SHA-256。
 */
[[nodiscard]] base::Result<void> verify_artifact(const Manifest &manifest,
    Artifact artifact,
    std::string_view bytes,
    const ManifestLimits &limits);

/**
 * 完整解析 manifest 后，生成绑定 manifest 字节与快照版本的规范 COMPLETE 内容。
 */
[[nodiscard]] base::Result<std::string> completion_marker(
    std::string_view manifest_bytes, const ManifestLimits &limits);

/**
 * 重新生成预期 COMPLETE 并逐字节比较。
 */
[[nodiscard]] base::Result<void> verify_completion(
    std::string_view manifest_bytes, std::string_view marker, const ManifestLimits &limits);

} // namespace finch::snapshot

#endif // MANIFEST_HPP
