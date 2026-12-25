/*
 * PROJECT : FINCH
 * FILE    : writer.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 快照写出与原子发布
 */

#ifndef WRITER_HPP
#define WRITER_HPP

#include <string>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/result.hpp>
#include <finch/base/snapshot_version.hpp>
#include <finch/document/document.hpp>
#include <finch/document/document_store.hpp>
#include <finch/index/lexicon.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/snapshot/manifest.hpp>

namespace finch::snapshot {

/**
 * 调用方提供的快照身份与来源声明。
 */
struct SnapshotMetadata final {
    finch::base::SnapshotVersion snapshot; // 快照版本号，正式目录名取其十进制
    std::string build_version;             // 稳定构建身份，1–128 位 ASCII
    Provenance search_provenance;          // 搜索分支输入与配置摘要
    Provenance recommendation_provenance;  // 推荐分支输入与配置摘要
};

/**
 * 快照写出的八项预算，均须为正数，等于上限合法。
 */
struct SnapshotWriteLimits final {
    finch::document::DocumentStoreLimits documents; // 记录、文档库与偏移表预算
    ManifestLimits manifest;                        // 清单与 payload 字节预算
};

/**
 * 原子发布后父目录同步是否成功。
 */
enum class PublicationDurability {
    synced,     // 文件、临时目录与父目录都同步成功
    unconfirmed // 已发布但持久性未确认，保留正式目录
};

/**
 * 已发布快照的结果。
 */
struct PublishedSnapshot final {
    Manifest manifest;                // 实际发布的完整清单
    PublicationDurability durability; // 同步是否确认
    int system_errno;                 // 首个父目录 fsync/close 的 errno，成功为 0
};

/**
 * 编码、写入并回读校验八个文件，再以无覆盖原子重命名发布到 父目录/版本号。
 */
[[nodiscard]] base::Result<PublishedSnapshot> write_snapshot(const std::string &parent_path,
    const std::vector<finch::document::Document> &documents,
    const finch::index::WeightedIndex &search,
    const finch::index::RecommendationDictionary &recommendation,
    const SnapshotMetadata &metadata,
    const SnapshotWriteLimits &limits);

} // namespace finch::snapshot

#endif // WRITER_HPP
