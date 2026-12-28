/*
 * PROJECT : FINCH
 * FILE    : search_service.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 在线查询业务服务
 */

#ifndef SEARCH_SERVICE_HPP
#define SEARCH_SERVICE_HPP

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>

#include <finch/base/result.hpp>
#include <finch/cache/versioned_lru.hpp>
#include <finch/protocol/frame_codec.hpp>
#include <finch/snapshot/loader.hpp>
#include <finch/snapshot/manager.hpp>
#include <finch/text/text_pipeline.hpp>
#include <finch/service/search_task.hpp>

namespace finch::service {

/**
 * 启动时固定的服务配置；预算只能降低上限，不是进程级硬限。
 */
struct SearchServiceConfig final {
    std::string parent;                                          // 完整快照父目录
    std::uint64_t version = 0;                                   // 显式快照版本
    std::string tokenizer = "english";                           // english 或 cppjieba
    std::string stopwords;                                       // 可选停用词文件路径
    std::string dictionary;                                      // cppjieba 主词典路径
    std::string model;                                           // cppjieba HMM 模型路径
    std::string user;                                            // cppjieba 可选用户词典路径
    bool hmm = true;                                             // cppjieba 是否启用 HMM
    std::uint64_t query_bytes = 65536;                           // 单次查询/键字节上限
    std::uint64_t max_k = 100;                                   // top_k 上限
    std::uint64_t work = 50000000;                               // 查询/摘要/高亮/推荐工作预算
    std::uint64_t output_bytes = protocol::frame_max_body_bytes; // 响应 Body 字节上限
    std::uint64_t snapshot_bytes = 512U * 1024U * 1024U;         // 快照单文件与文档库预算
    std::uint64_t resource_bytes = 16U * 1024U * 1024U;          // 单个资源文件装载预算
    cache::LruConfig cache;                                      // 进程内查询缓存预算；capacity=0 禁用
};

// 单次 execute 的缓存观察值，不能用共享计数差推断
enum class CacheObservation {
    not_checked, // 未进入缓存检查（如请求 schema 非法）
    disabled,    // 缓存容量为 0
    miss,        // 检查缓存但未命中
    hit,         // 命中并返回缓存 Body
    unavailable  // 缓存分配失败，已继续正常计算
};

// 成功拥有完整JSON对象Body（无LF），失败为六种线上安全状态之一，无部分结果
using SearchServiceResult = std::variant<std::string, protocol::ErrorStatus>;

/**
 * 持有当前快照与只读查询资源的服务对象，供 worker 线程并发调用。
 * 不可复制、不可移动；配置与初始化后的分词资源只读。
 */
class SearchService final {
public:
    /**
     * 校验配置、装载初始快照与停用词/分词器资源，并复核资源 SHA。
     */
    [[nodiscard]] static base::Result<std::unique_ptr<SearchService>> create(
        SearchServiceConfig config);

    ~SearchService() noexcept;
    SearchService(const SearchService &) = delete;
    SearchService &operator=(const SearchService &) = delete;
    SearchService(SearchService &&) = delete;
    SearchService &operator=(SearchService &&) = delete;

    /**
     * 原子取得当前快照的拥有句柄；跨发布仍拥有同一完整 Reader。
     */
    [[nodiscard]] snapshot::SnapshotHandle current_snapshot() const noexcept;

    /**
     * 单控制者显式发布完整候选；沿 SnapshotManager 判定，固定查询资源不随之替换。
     */
    [[nodiscard]] snapshot::SnapshotPublishResult publish_candidate(
        snapshot::SnapshotHandle candidate) noexcept;

    /**
     * 为指定版本构造加载请求：使用服务的快照父目录与读取预算，不访问文件。
     */
    [[nodiscard]] base::Result<snapshot::SnapshotLoadRequest> candidate_request(
        std::uint64_t version) const;

    /**
     * 候选与当前快照的搜索/推荐配置摘要都相同，才与固定分词资源相容。
     */
    [[nodiscard]] bool compatible(
        const snapshot::SnapshotHandle &candidate) const noexcept;

    /**
     * 单控制者提交加载请求；首次提交时懒创建 SnapshotLoader。
     */
    [[nodiscard]] snapshot::SnapshotLoadSubmit try_load_candidate(
        snapshot::SnapshotLoadRequest request);

    /**
     * 单控制者取加载完成值并释放单槽；未创建 Loader 时返回 nullopt。
     */
    [[nodiscard]] std::optional<snapshot::SnapshotLoadCompletion>
    take_loaded_candidate();

    /**
     * 永久关闭加载入口并 join 加载线程，幂等。
     */
    void stop_loading();

    /**
     * 每次按当前快照生成公开 SERVER_INFO JSON，无路径信息。
     */
    [[nodiscard]] std::string server_info() const;

    /**
     * 已装载的只读查询管线。
     */
    [[nodiscard]] const text::TextPipeline &pipeline() const noexcept;

    /**
     * 当前快照版本号。
     */
    [[nodiscard]] std::uint64_t index_version() const noexcept;

    /**
     * 启动时固定的服务配置。
     */
    [[nodiscard]] const SearchServiceConfig &config() const noexcept;

    /**
     * 进程内查询缓存的同步统计快照。
     */
    [[nodiscard]] cache::LruStats cache_stats() const;

    /**
     * 校验业务schema并执行SEARCH/SUGGEST，每次调用使用同一当前快照句柄。
     * observation 与 snapshot_version 可空，只写本次调用局部结果。
     */
    [[nodiscard]] SearchServiceResult execute(const SearchTask &task,
        CacheObservation *observation = nullptr,
        std::optional<std::uint64_t> *snapshot_version = nullptr) const;

private:
    struct Impl;
    explicit SearchService(std::unique_ptr<Impl> state) noexcept;

    std::unique_ptr<Impl> state_; // 拥有快照管理器、查询管线、缓存和配置
};

} // namespace finch::service

#endif // SEARCH_SERVICE_HPP
