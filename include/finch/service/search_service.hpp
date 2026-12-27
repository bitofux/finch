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
#include <string>
#include <variant>

#include <finch/base/result.hpp>
#include <finch/protocol/frame_codec.hpp>
#include <finch/snapshot/reader.hpp>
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
};

// 成功拥有完整JSON对象Body（无LF），失败为六种线上安全状态之一，无部分结果
using SearchServiceResult = std::variant<std::string, protocol::ErrorStatus>;

/**
 * 持有固定快照与只读查询资源的服务对象，供 worker 线程并发调用。
 * 不可复制、不可移动；配置与初始化后的分词资源只读。
 */
class SearchService final {
public:
    /**
     * 校验配置、装载快照与停用词/分词器资源，并复核资源 SHA。
     */
    [[nodiscard]] static base::Result<std::unique_ptr<SearchService>> create(
        SearchServiceConfig config);

    ~SearchService() noexcept;
    SearchService(const SearchService &) = delete;
    SearchService &operator=(const SearchService &) = delete;
    SearchService(SearchService &&) = delete;
    SearchService &operator=(SearchService &&) = delete;

    /**
     * 当前快照的只读读取器。
     */
    [[nodiscard]] const snapshot::SnapshotReader &snapshot() const noexcept;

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
     * 校验业务schema并执行SEARCH/SUGGEST，每次调用使用当前固定快照。
     */
    [[nodiscard]] SearchServiceResult execute(const SearchTask &task) const;

private:
    struct Impl;
    explicit SearchService(std::unique_ptr<Impl> state) noexcept;

    std::unique_ptr<Impl> state_; // 拥有固定快照、查询管线和配置
};

} // namespace finch::service

#endif // SEARCH_SERVICE_HPP
