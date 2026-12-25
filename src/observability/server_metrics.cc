/*
 * PROJECT : FINCH
 * FILE    : server_metrics.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 服务指标基础实现 
 */

#include <finch/observability/server_metrics.hpp>

#include <algorithm>

namespace finch::observability {

void Latency::observe(std::uint64_t elapsed_us, bool success) noexcept {
    count = add(count, 1);
    if (!success) {
        failures = add(failures, 1);
    }
    sum_us = add(sum_us, elapsed_us);
    max_us = std::max(max_us, elapsed_us);
    // 找到第一个 >= elapsed_us 的桶上界，超过全部上界进入第 6 桶
    const auto bucket = static_cast<std::size_t>(
        std::lower_bound(latency_bounds_us.begin(), latency_bounds_us.end(), elapsed_us)
        - latency_bounds_us.begin());
    buckets[bucket] = add(buckets[bucket], 1);
}

void QueryCounters::record(QueryKind kind, std::uint64_t elapsed_us, bool success) noexcept {
    try {
        const std::lock_guard<std::mutex> lock(mutex_);
        (kind == QueryKind::search ? totals_.search : totals_.suggest).observe(elapsed_us, success);
    } catch (...) {
        failed_.store(true, std::memory_order_relaxed);
    }
}

QueryTotals QueryCounters::snapshot() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    auto copy = totals_;
    copy.collection_failed = failed_.load(std::memory_order_relaxed);
    return copy;
}

} // namespace finch::observability
