/*
 * PROJECT : FINCH
 * FILE    : versioned_lru.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-28
 * BRIEF   : 版本化进程内 LRU
 */

#ifndef VERSIONED_LRU_HPP
#define VERSIONED_LRU_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace finch::cache {

/**
 * 缓存业务域；搜索与推荐永不共用同一个键。
 */
enum class Operation {
    search, // SEARCH 请求
    suggest // SUGGEST 请求
};

/**
 * 拥有精确键；不拼接分隔符，不保存请求关联号或连接身份。
 */
struct CacheKey final {
    std::uint64_t index_version = 0;         // 完整快照版本，0 与 UINT64_MAX 均合法
    Operation operation = Operation::search; // 业务域
    std::string query;                       // 已按固定策略规范化的拥有文本
    std::string parameters;                  // 无歧义编码的全部结果/预算参数
    /** 精确元组序，不依赖哈希或字符串分隔符。 */
    [[nodiscard]] bool operator<(const CacheKey &other) const noexcept;
};

/**
 * 固定容量；charge 只计两份键字符串与 Body 长度，不含容器元数据。
 */
struct LruConfig final {
    std::size_t capacity = 0;                   // [0,4096]；0 禁用
    std::size_t bytes = 8U * 1024U * 1024U;     // 正预算且 <=64MiB
    std::size_t max_value_bytes = 256U * 1024U; // 正预算且 <=1MiB，且 <=bytes
};

/**
 * 同一次锁内取得的值快照；uint64 累计计数饱和，不回绕。
 */
struct LruStats final {
    std::uint64_t hits = 0;      // 成功 get
    std::uint64_t misses = 0;    // 未命中 get
    std::uint64_t evictions = 0; // 容量或字节预算导致的真实淘汰
    std::size_t entries = 0;     // 当前驻留条目数
    std::size_t bytes = 0;       // 当前驻留 charge
};

/**
 * mutex 保护精确键 map 与最近使用 list 的版本感知 LRU。
 * 不可复制/移动；所有方法可并发，构造/析构须无并行调用。
 */
class VersionedLru final {
public:
    /** 固定预算并建立空缓存；非法配置抛 std::invalid_argument。 */
    explicit VersionedLru(LruConfig config = {});
    ~VersionedLru() noexcept;
    VersionedLru(const VersionedLru &) = delete;
    VersionedLru &operator=(const VersionedLru &) = delete;
    VersionedLru(VersionedLru &&) = delete;
    VersionedLru &operator=(VersionedLru &&) = delete;

    /** 命中复制独立 Body 并提升 MRU；未命中计 miss。 */
    [[nodiscard]] std::optional<std::string> get(const CacheKey &key);

    /** 事务式插入/替换并提升 MRU；超预算返回 false 且保持旧内容。 */
    [[nodiscard]] bool put(const CacheKey &key, std::string_view value);

    /** 同步值快照，不改变 LRU。 */
    [[nodiscard]] LruStats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> state_; // 独占容器与 mutex
};

} // namespace finch::cache

#endif // VERSIONED_LRU_HPP
