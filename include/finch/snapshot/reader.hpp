/*
 * PROJECT : FINCH
 * FILE    : reader.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 快照加载与校验
 */

#ifndef READER_HPP
#define READER_HPP

#include <memory>
#include <string>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/result.hpp>
#include <finch/base/snapshot_version.hpp>
#include <finch/document/document.hpp>
#include <finch/document/document_store.hpp>
#include <finch/index/inverted_index.hpp>
#include <finch/index/lexicon.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/snapshot/manifest.hpp>

namespace finch::snapshot {

/**
 * 快照读取的预算组合，所有配置项均须为正数。
 */
struct SnapshotReadLimits final {
    finch::document::DocumentStoreLimits documents;              // 记录、文档库与偏移表预算
    ManifestLimits manifest;                                     // 清单与 payload 字节预算
    finch::index::InvertedIndexLimits search;                    // 搜索词表、文档、TF、关系预算
    finch::index::RecommendationDictionaryLimits recommendation; // 推荐词典与字符关系预算
};

/**
 * 只读快照：拥有清单、文档、搜索索引、权重和推荐词典；不可复制，可移动。
 */
class SnapshotReader final {
public:
    SnapshotReader(const SnapshotReader &) = delete;
    SnapshotReader &operator=(const SnapshotReader &) = delete;
    SnapshotReader(SnapshotReader &&other) noexcept;
    SnapshotReader &operator=(SnapshotReader &&other) noexcept;
    ~SnapshotReader();

    /**
     * 完整校验正式快照的八个文件，成功后一次返回拥有的 SnapshotReader。
     */
    [[nodiscard]] static base::Result<SnapshotReader> open(const std::string &parent_path,
        finch::base::SnapshotVersion expected_version,
        const SnapshotReadLimits &limits);

    /**
     * 借用完整清单；移动后返回 nullptr。
     */
    [[nodiscard]] const Manifest *manifest() const & noexcept;
    const Manifest *manifest() const && = delete;

    /**
     * 借用搜索部件（原始倒排 + TF-IDF 权重）；移动后返回 nullptr。
     */
    [[nodiscard]] const finch::index::WeightedIndex *search() const & noexcept;
    const finch::index::WeightedIndex *search() const && = delete;

    /**
     * 借用独立推荐词典；移动后返回 nullptr。
     */
    [[nodiscard]] const finch::index::RecommendationDictionary *recommendation() const & noexcept;
    const finch::index::RecommendationDictionary *recommendation() const && = delete;

    /**
     * 借用按 DocumentId 升序的完整文档列表；移动后返回 nullptr。
     */
    [[nodiscard]] const std::vector<finch::document::Document> *documents() const & noexcept;
    const std::vector<finch::document::Document> *documents() const && = delete;

    /**
     * 按 DocumentId 二分查找文档；未知 ID 或移动后返回 nullptr。
     */
    [[nodiscard]] const finch::document::Document *document(
        finch::base::DocumentId id) const & noexcept;
    const finch::document::Document *document(finch::base::DocumentId) const && = delete;

private:
    struct State; // 唯一拥有的全部已验证部件
    explicit SnapshotReader(std::unique_ptr<State> state) noexcept;

    std::unique_ptr<State> state_; // 拥有全部加载结果；移空为 nullptr
};

} // namespace finch::snapshot

#endif // READER_HPP
