/*
 * PROJECT : FINCH
 * FILE    : versioned_lru.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-28
 * BRIEF   : 版本化进程内 LRU 实现
 */

#include <finch/cache/versioned_lru.hpp>

#include <iterator>
#include <limits>
#include <list>
#include <map>
#include <mutex>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace finch::cache {

bool CacheKey::operator<(const CacheKey &other) const noexcept {
    return std::tie(index_version, operation, query, parameters)
           < std::tie(other.index_version, other.operation, other.query, other.parameters);
}

namespace {

void increment(std::uint64_t &value) noexcept {
    if (value != std::numeric_limits<std::uint64_t>::max()) {
        ++value;
    }
}

LruConfig validate(LruConfig config) {
    if (config.capacity > 4096 || config.bytes == 0 || config.bytes > 64U * 1024U * 1024U
        || config.max_value_bytes == 0 || config.max_value_bytes > 1024U * 1024U
        || config.max_value_bytes > config.bytes) {
        throw std::invalid_argument("invalid LRU config");
    }
    return config;
}

} // namespace

struct VersionedLru::Impl final {
    struct Entry final {
        CacheKey key;      // 精确键，同时供 map 查找
        std::string body;  // 成功响应 Body 的独立副本
        std::size_t charge = 0; // 两份键字符串与 Body 的总字节
    };

    const LruConfig config; // 启动时固定的容量与双预算
    mutable std::mutex mutex; // 保护以下全部状态
    std::list<Entry> recent;  // front 为 MRU；splice 不分配、不失效迭代器
    std::map<CacheKey, std::list<Entry>::iterator> lookup; // 键到 recent 节点
    LruStats report;          // 命中、未命中、淘汰与驻留统计

    explicit Impl(LruConfig value) : config(value) {}

    // 临时超额最多一个已完整构造条目；提交后只执行无抛操作
    void evict() noexcept {
        while (recent.size() > config.capacity || report.bytes > config.bytes) {
            const auto last = std::prev(recent.end());
            report.bytes -= last->charge;
            lookup.erase(last->key);
            recent.erase(last);
            increment(report.evictions);
        }
        report.entries = recent.size();
    }
};

VersionedLru::VersionedLru(LruConfig config) : state_(std::make_unique<Impl>(validate(config))) {}

VersionedLru::~VersionedLru() noexcept = default;

std::optional<std::string> VersionedLru::get(const CacheKey &key) {
    auto &state = *state_;
    const std::lock_guard<std::mutex> guard(state.mutex);
    const auto found = state.lookup.find(key);
    if (found == state.lookup.end()) {
        increment(state.report.misses);
        return std::nullopt;
    }
    // 复制成功后才提交 hit 与最近使用，分配失败保持原顺序和统计
    std::optional<std::string> result{found->second->body};
    state.recent.splice(state.recent.begin(), state.recent, found->second);
    increment(state.report.hits);
    return result;
}

bool VersionedLru::put(const CacheKey &key, std::string_view value) {
    auto &state = *state_;
    const auto &config = state.config;
    // 逐次减法准入，任意 size_t 长度也不会发生乘加回绕
    if (config.capacity == 0 || value.size() > config.max_value_bytes
        || value.size() > config.bytes) {
        return false;
    }
    std::size_t left = config.bytes - value.size();
    if (key.query.size() > left / 2) {
        return false;
    }
    left -= 2 * key.query.size();
    if (key.parameters.size() > left / 2) {
        return false;
    }
    left -= 2 * key.parameters.size();
    const auto charge = config.bytes - left;

    const std::lock_guard<std::mutex> guard(state.mutex);
    const auto found = state.lookup.find(key);
    if (found != state.lookup.end()) {
        // 先完成唯一潜在分配，再替换；失败时旧 Body、顺序和统计不变
        std::string replacement(value);
        auto &entry = *found->second;
        state.report.bytes = state.report.bytes - entry.charge + charge;
        entry.body.swap(replacement);
        entry.charge = charge;
        state.recent.splice(state.recent.begin(), state.recent, found->second);
    } else {
        state.recent.push_front({key, std::string(value), charge});
        try {
            state.lookup.emplace(state.recent.front().key, state.recent.begin());
        } catch (...) {
            state.recent.pop_front();
            throw;
        }
        state.report.bytes += charge; // 两个合法 charge 之和不超过 128MiB
    }
    state.evict();
    return true;
}

LruStats VersionedLru::stats() const {
    const auto &state = *state_;
    const std::lock_guard<std::mutex> guard(state.mutex);
    return state.report;
}

} // namespace finch::cache
