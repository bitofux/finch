/*
 * PROJECT : FINCH
 * FILE    : manager.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-28
 * BRIEF   : 当前快照与同步加载结果管理
 */

#ifndef MANAGER_HPP
#define MANAGER_HPP

#include <cstdint>
#include <memory>
#include <string>

#include <finch/base/result.hpp>
#include <finch/base/snapshot_version.hpp>
#include <finch/snapshot/reader.hpp>

namespace finch::snapshot {

/**
 * 完整只读快照的共享所有权；最后一个所有者释放后才销毁 Reader。
 */
using SnapshotHandle = std::shared_ptr<const SnapshotReader>;

/**
 * 一次已完成加载的拥有报告；成功拥有候选，失败保留 Reader 原始诊断。
 */
struct SnapshotLoadResult final {
    std::uint64_t requested_version = 0;   // 请求身份；失败时同样保留
    base::Result<SnapshotHandle> outcome;  // 非空候选或原始失败诊断
};

/**
 * 显式发布判定；不按版本数值排序，加载成功本身不触发发布。
 */
enum class SnapshotPublishResult {
    published,         // 已替换 current；已有读者继续拥有旧 Reader
    unchanged,         // 候选与 current 是同一 Reader 对象
    invalid_candidate  // 空句柄或移空 Reader，current 保持
};

/**
 * 管理当前快照及最后一次加载报告。
 * current 可与 current、publish_candidate 和 load_candidate 并发；
 * last_load 与 load_candidate 由单控制者串行调用。
 */
class SnapshotManager final {
public:
    SnapshotManager(const SnapshotManager &) = delete;
    SnapshotManager &operator=(const SnapshotManager &) = delete;
    SnapshotManager(SnapshotManager &&) = delete;
    SnapshotManager &operator=(SnapshotManager &&) = delete;

    // 释放自身份额；外部句柄和报告仍有效
    ~SnapshotManager() = default;

    /** 同步完整加载初始快照，成功后才返回管理器。 */
    [[nodiscard]] static base::Result<std::unique_ptr<SnapshotManager>> open(
        const std::string &parent_path,
        finch::base::SnapshotVersion version,
        const SnapshotReadLimits &limits);

    /** 原子取得非空拥有句柄；不分配，跨发布仍拥有同一完整 Reader。 */
    [[nodiscard]] SnapshotHandle current() const noexcept;

    /** 原子发布完整只读 Reader；不分配、不读文件、不改最后加载报告。 */
    [[nodiscard]] SnapshotPublishResult publish_candidate(SnapshotHandle candidate) noexcept;

    /** 返回非空拥有报告；后续替换不使已有报告失效。 */
    [[nodiscard]] std::shared_ptr<const SnapshotLoadResult> last_load() const noexcept;

    /** 同步完整校验候选并保存本次报告；成功和普通失败都不改变 current。 */
    [[nodiscard]] std::shared_ptr<const SnapshotLoadResult> load_candidate(
        const std::string &parent_path,
        finch::base::SnapshotVersion version,
        const SnapshotReadLimits &limits);

private:
    SnapshotManager(SnapshotHandle current,
        std::shared_ptr<const SnapshotLoadResult> report) noexcept;

    SnapshotHandle current_; // 完整 Reader，仅通过 shared_ptr 原子自由函数访问
    std::shared_ptr<const SnapshotLoadResult> last_load_; // 控制者串行替换
};

} // namespace finch::snapshot

#endif // MANAGER_HPP
