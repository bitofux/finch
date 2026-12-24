/*
 * PROJECT : FINCH
 * FILE    : test_simhash.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <finch/document/simhash.hpp>

using finch::document::hamming_distance;
using finch::document::make_simhash;
using finch::document::SimHash64;
using finch::document::SimHashLimits;
using finch::text::DocumentTermFrequencies;

namespace {
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();
const SimHashLimits broad{100, 100, 4096, maximum};

// 断言成功且指纹等于指定bits
bool expect(const DocumentTermFrequencies &tf, std::uint64_t bits) {
    auto result = make_simhash(tf, broad);
    return result && result.value() && result.value()->bits == bits;
}

// 断言失败且context等于给定值
bool fails(
    const DocumentTermFrequencies &tf, const SimHashLimits &limits, std::string_view context) {
    auto result = make_simhash(tf, limits);
    return !result && result.error().context == context;
}
} // namespace

int main() {
    // 1. 固定哈希值：与Siftwing测试相同的独立参考值
    constexpr std::uint64_t a = 0x82a2a958a9bece5bULL;
    constexpr std::uint64_t b = 0x6e673288764ad2d0ULL;

    CHECK(expect({{{"a", 1}}, 1}, a));
    CHECK(expect({{{"b", 1}}, 1}, b));
    CHECK(expect({{{"中国", 1}}, 1}, 0xb76ab2bc7f31fcf1ULL));
    CHECK(expect({{{"😀", 1}}, 1}, 0xda89b0991f06f386ULL));

    // 2. 投票规则：等票平局为0，即按位与；多数票决定；整体放大不改变结果
    CHECK(expect({{{"a", 1}, {"b", 1}}, 2}, a & b));
    CHECK(expect({{{"a", 3}, {"b", 2}}, 5}, a));
    CHECK(expect({{{"a", 300}, {"b", 200}}, 500}, a));
    CHECK(expect({{{"a", maximum}}, maximum}, a));
    CHECK(expect({{{"a", maximum / 2 + 1}, {"b", maximum / 2}}, maximum}, a));
    CHECK(expect({{{"a", maximum / 2}, {"b", maximum / 2}}, maximum - 1}, a & b));

    // 3. 空词频成功但没有指纹；0位型本身合法
    {
        auto empty = make_simhash({}, broad);
        CHECK(empty && !empty.value());
        CHECK(SimHash64{0}.bits == 0);
    }

    // 4. 词频表校验失败
    CHECK(fails({{}, 1}, broad, "simhash.table"));
    CHECK(fails({{{"a", 0}}, 0}, broad, "simhash.table"));
    CHECK(fails({{{"a", 1}}, 2}, broad, "simhash.table"));
    CHECK(fails({{{"a", maximum}, {"b", 1}}, maximum}, broad, "simhash.overflow"));
    CHECK(fails({{{"", 1}}, 1}, broad, "simhash.term"));
    for (const std::string &word : {"a b", "a\tb", "a\nb", "a　b", "a\xc2\x85"}) {
        CHECK(fails({{{word, 1}}, 1}, broad, "simhash.term"));
    }

    // 5. 非法UTF-8和NUL
    const std::array<std::string, 8> invalid{"\x80",
        "\xc0\xaf",
        "\xe2\x82",
        "\xed\xa0\x80",
        "\xf4\x90\x80\x80",
        "\xff",
        "\xe0\x80\xaf",
        "\xf0\x80\x80\xaf"};
    for (const auto &word : invalid) {
        CHECK(fails({{{word, 1}}, 1}, broad, "simhash.utf8"));
    }
    CHECK(fails({{{std::string("a\0b", 3), 1}}, 1}, broad, "simhash.nul"));
    CHECK(fails({{{"", 0}, {"z\xff", 1}}, 1}, broad, "simhash.utf8"));

    // 6. 预算：等于上限合法，少一失败，为零报limits
    {
        const DocumentTermFrequencies two{{{"aa", 2}, {"bb", 1}}, 3};
        const SimHashLimits exact{2, 2, 4, 3};
        CHECK(make_simhash(two, exact));

        auto l = exact;
        --l.max_distinct_terms;
        CHECK(fails(two, l, "simhash.distinct_terms"));
        l = exact;
        --l.max_term_bytes;
        CHECK(fails(two, l, "simhash.term_bytes"));
        l = exact;
        --l.max_vocabulary_bytes;
        CHECK(fails(two, l, "simhash.vocabulary_bytes"));
        l = exact;
        --l.max_total_tokens;
        CHECK(fails(two, l, "simhash.total_tokens"));

        CHECK(fails({}, {0, 1, 1, 1}, "simhash.limits"));
        CHECK(fails({}, {1, 0, 1, 1}, "simhash.limits"));
        CHECK(fails({}, {1, 1, 0, 1}, "simhash.limits"));
        CHECK(fails({}, {1, 1, 1, 0}, "simhash.limits"));
    }

    // 7. 汉明距离：独立逐位计算验证，再验证全部64个位置
    for (std::uint64_t left = 0; left < 256; ++left) {
        for (std::uint64_t right = 0; right < 256; ++right) {
            std::uint32_t count = 0;
            for (unsigned bit = 0; bit < 8; ++bit) {
                count += static_cast<std::uint32_t>(((left >> bit) & 1U) != ((right >> bit) & 1U));
            }
            CHECK(hamming_distance({left}, {right}) == count);
        }
    }
    for (unsigned bit = 0; bit < 64; ++bit) {
        CHECK(hamming_distance({0}, {std::uint64_t{1} << bit}) == 1);
    }
    CHECK(hamming_distance({0}, {maximum}) == 64);

    std::cout << "ok\n";
    return 0;
}
