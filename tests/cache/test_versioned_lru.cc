/*
 * PROJECT : FINCH
 * FILE    : test_versioned_lru.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-28
 * BRIEF   : 版本化 LRU 键、预算、淘汰与统计测试
 */

#include "../support/check.hpp"

#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

#include <finch/cache/versioned_lru.hpp>

using namespace finch::cache;

namespace {

CacheKey key(std::uint64_t version, Operation operation, std::string query,
    std::string parameters = "p") {
    return CacheKey{version, operation, std::move(query), std::move(parameters)};
}

bool rejects(LruConfig config) {
    try {
        VersionedLru lru(config);
    } catch (const std::invalid_argument &) {
        return true;
    }
    return false;
}

} // namespace

int main() {
    // 1. 非法配置在构造时拒绝，边界值可用
    {
        CHECK(rejects({4097, 8U << 20, 1024}));
        CHECK(rejects({1, 0, 1024}));
        CHECK(rejects({1, 65U << 20, 1024}));
        CHECK(rejects({1, 1024, 0}));
        CHECK(rejects({1, 1024, 2048}));
        CHECK(rejects({1, 2048, (1024U << 10) + 1}));
        CHECK(!rejects({0, 8U << 20, 256U << 10}));
        CHECK(!rejects({4096, 64U << 20, 1U << 20}));
    }

    // 2. capacity=0 禁用：put 拒绝，get 仍计 miss
    {
        VersionedLru lru({0, 1U << 20, 1024});
        const auto sample = key(1, Operation::search, "q");
        CHECK(!lru.put(sample, "body"));
        CHECK(!lru.get(sample));
        const auto stats = lru.stats();
        CHECK(stats.hits == 0);
        CHECK(stats.misses == 1);
        CHECK(stats.evictions == 0);
        CHECK(stats.entries == 0);
        CHECK(stats.bytes == 0);
    }

    // 3. 命中返回独立副本，统计与 charge 正确
    {
        VersionedLru lru({2, 1U << 20, 1024});
        const auto sample = key(1, Operation::search, "q");
        CHECK(lru.put(sample, "body"));
        auto first = lru.get(sample);
        CHECK(first && *first == "body");
        *first = "changed";
        const auto second = lru.get(sample);
        CHECK(second && *second == "body");
        const auto stats = lru.stats();
        CHECK(stats.hits == 2);
        CHECK(stats.misses == 0);
        CHECK(stats.entries == 1);
        CHECK(stats.bytes == 2 * sample.query.size() + 2 * sample.parameters.size() + 4);
    }

    // 4. 命中提升 MRU，容量满时淘汰最久未使用
    {
        VersionedLru lru({2, 1U << 20, 1024});
        const auto a = key(1, Operation::search, "a");
        const auto b = key(1, Operation::search, "b");
        const auto c = key(1, Operation::search, "c");
        CHECK(lru.put(a, "A"));
        CHECK(lru.put(b, "B"));
        CHECK(lru.get(a));
        CHECK(lru.put(c, "C"));
        CHECK(!lru.get(b));
        CHECK(lru.get(a));
        CHECK(lru.get(c));
        CHECK(lru.stats().evictions == 1);
        CHECK(lru.stats().entries == 2);
    }

    // 5. 同键更新不增加条目，旧值被替换
    {
        VersionedLru lru({2, 1U << 20, 1024});
        const auto sample = key(1, Operation::suggest, "k");
        CHECK(lru.put(sample, "one"));
        CHECK(lru.put(sample, "two"));
        CHECK(lru.stats().entries == 1);
        const auto value = lru.get(sample);
        CHECK(value && *value == "two");
    }

    // 6. 超单值或总预算时拒绝，旧内容与统计保持不变
    {
        VersionedLru lru({2, 64, 32});
        const auto sample = key(1, Operation::search, "k");
        CHECK(lru.put(sample, "old"));
        CHECK(!lru.put(sample, std::string(33, 'x')));
        const auto value = lru.get(sample);
        CHECK(value && *value == "old");
        CHECK(lru.stats().entries == 1);
        const auto big = key(1, Operation::search, std::string(20, 'q'), std::string(20, 'p'));
        CHECK(!lru.put(big, "v"));
        CHECK(lru.stats().entries == 1);
    }

    // 7. 版本和业务域互相隔离
    {
        VersionedLru lru({4, 1U << 20, 1024});
        CHECK(lru.put(key(1, Operation::search, "q"), "v1"));
        CHECK(lru.put(key(2, Operation::search, "q"), "v2"));
        CHECK(lru.put(key(1, Operation::suggest, "q"), "s1"));
        const auto v1 = lru.get(key(1, Operation::search, "q"));
        const auto v2 = lru.get(key(2, Operation::search, "q"));
        const auto s1 = lru.get(key(1, Operation::suggest, "q"));
        CHECK(v1 && *v1 == "v1");
        CHECK(v2 && *v2 == "v2");
        CHECK(s1 && *s1 == "s1");
    }

    std::cout << "ok\n";
    return 0;
}
