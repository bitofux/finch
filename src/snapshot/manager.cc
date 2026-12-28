/*
 * PROJECT : FINCH
 * FILE    : manager.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-28
 * BRIEF   : 当前快照与同步加载结果管理实现
 */

#include <finch/snapshot/manager.hpp>

#include <atomic>
#include <utility>

namespace finch::snapshot {

namespace {

// 完整校验后转成共享只读句柄；失败原样返回 Reader 诊断
base::Result<SnapshotHandle> load(
    const std::string &parent, finch::base::SnapshotVersion version,
    const SnapshotReadLimits &limits) {
    auto reader = SnapshotReader::open(parent, version, limits);
    if (!reader) {
        return base::Result<SnapshotHandle>::failure(std::move(reader).error());
    }
    return base::Result<SnapshotHandle>::success(
        std::make_shared<const SnapshotReader>(std::move(reader).value()));
}

} // namespace

SnapshotManager::SnapshotManager(
    SnapshotHandle current, std::shared_ptr<const SnapshotLoadResult> report) noexcept
    : current_(std::move(current)), last_load_(std::move(report)) {}

base::Result<std::unique_ptr<SnapshotManager>> SnapshotManager::open(
    const std::string &parent_path,
    finch::base::SnapshotVersion version,
    const SnapshotReadLimits &limits) {
    using Output = base::Result<std::unique_ptr<SnapshotManager>>;
    auto loaded = load(parent_path, version, limits);
    if (!loaded) {
        return Output::failure(std::move(loaded).error());
    }
    // 复制共享指针供 current，报告再接管原 Result；候选仍只加载一次
    auto current = loaded.value();
    auto report = std::make_shared<const SnapshotLoadResult>(
        SnapshotLoadResult{version.value(), std::move(loaded)});
    return Output::success(std::unique_ptr<SnapshotManager>(
        new SnapshotManager(std::move(current), std::move(report))));
}

SnapshotHandle SnapshotManager::current() const noexcept {
    return std::atomic_load_explicit(&current_, std::memory_order_acquire);
}

SnapshotPublishResult SnapshotManager::publish_candidate(SnapshotHandle candidate) noexcept {
    // 只接受完整 Reader；空句柄或移空对象不切换在线版本
    if (!candidate || !candidate->manifest() || !candidate->search()
        || !candidate->recommendation() || !candidate->documents()) {
        return SnapshotPublishResult::invalid_candidate;
    }
    if (current() == candidate) {
        return SnapshotPublishResult::unchanged;
    }
    // 返回的旧份额在原子设施内部锁外析构，不在该锁下回收整库
    const auto previous =
        std::atomic_exchange_explicit(&current_, std::move(candidate), std::memory_order_acq_rel);
    (void)previous;
    return SnapshotPublishResult::published;
}

std::shared_ptr<const SnapshotLoadResult> SnapshotManager::last_load() const noexcept {
    return last_load_;
}

std::shared_ptr<const SnapshotLoadResult> SnapshotManager::load_candidate(
    const std::string &parent_path,
    finch::base::SnapshotVersion version,
    const SnapshotReadLimits &limits) {
    // 分配和完整 Reader 校验全部发生在替换前；最后共享指针赋值不抛异常
    auto report = std::make_shared<const SnapshotLoadResult>(
        SnapshotLoadResult{version.value(), load(parent_path, version, limits)});
    last_load_ = report;
    return report;
}

} // namespace finch::snapshot
