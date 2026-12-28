/*
 * PROJECT : FINCH
 * FILE    : loader.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-28
 * BRIEF   : 专用线程后台加载候选快照
 */

#ifndef LOADER_HPP
#define LOADER_HPP

#include <condition_variable>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include <finch/snapshot/manager.hpp>

namespace finch::snapshot {

/**
 * 一次后台加载的拥有型输入；文件须在加载期间保持可信稳定。
 */
struct SnapshotLoadRequest final {
    std::string parent_path;          // 拥有父目录路径，不借用提交者字符串
    base::SnapshotVersion version;    // 精确版本，不扫描最新版本
    SnapshotReadLimits limits;        // 本次完整校验的读取预算
};

/**
 * 提交判定；关闭优先于忙，拒绝不排队、不替换已有任务或结果。
 */
enum class SnapshotLoadSubmit {
    accepted, // 已交接，后台执行一次；可能在提交返回前完成
    busy,     // 唯一槽被等待、执行或尚未取走的结果占用
    stopped   // 已关闭，不可重启
};

/**
 * 一次已完成异步尝试；report 与 exception 恰有一个非空。
 */
struct SnapshotLoadCompletion final {
    std::uint64_t requested_version = 0; // 请求身份；异常路径也保留
    std::shared_ptr<const SnapshotLoadResult> report; // 普通成功/失败的 Manager 报告
    std::exception_ptr exception;                     // 加载抛出的原异常
};

/**
 * 专用线程串行完整加载候选，不自动发布当前快照。
 * 构造前须结束 Manager 的 last_load/load_candidate 操作；本线程独占其入口直至析构。
 */
class SnapshotLoader final {
public:
    /** 借用 Manager 并启动一个空闲等待线程。 */
    explicit SnapshotLoader(SnapshotManager &manager);
    /** 自动 stop、排空并 join。 */
    ~SnapshotLoader() noexcept;
    SnapshotLoader(const SnapshotLoader &) = delete;
    SnapshotLoader &operator=(const SnapshotLoader &) = delete;
    SnapshotLoader(SnapshotLoader &&) = delete;
    SnapshotLoader &operator=(SnapshotLoader &&) = delete;

    /** 尝试交接拥有输入，不等空位或加载完成。 */
    [[nodiscard]] SnapshotLoadSubmit try_submit(SnapshotLoadRequest request);
    /** 非等待地取走唯一完成值并释放槽位。 */
    [[nodiscard]] std::optional<SnapshotLoadCompletion> take_completed();
    /** 幂等关闭并唤醒；不取消已接受任务、不等待线程。 */
    void request_stop();
    /** 先请求停止，再排空并 join；禁止加载线程内自 join。 */
    void join();

private:
    void worker_main() noexcept;

    SnapshotManager &manager_; // 借用至析构；本线程独占其加载入口
    std::mutex mutex_; // 保护以下全部状态，不包 Reader 校验或候选销毁
    std::condition_variable wake_; // 空闲时睡眠，仅由提交或停止唤醒
    bool stopped_ = false; // 锁内单向关闭
    bool occupied_ = false; // 从接受到完成取走恒真
    std::optional<SnapshotLoadRequest> pending_; // 锁内交接给后台的拥有输入
    std::optional<SnapshotLoadCompletion> completed_; // 锁内发布，外部取走前不覆盖
    std::thread thread_; // 最后构造，之前所有后台可见字段已完成初始化
};

} // namespace finch::snapshot

#endif // LOADER_HPP
