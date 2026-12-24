/*
 * PROJECT : FINCH
 * FILE    : test_duplicate_decision.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 
 */
#include "support/check.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <finch/document/duplicate_decision.hpp>

using finch::base::DocumentId;
using finch::base::Result;
using finch::document::decide_duplicates;
using finch::document::DuplicateCandidate;
using finch::document::DuplicateDisposition;
using finch::document::DuplicateLimits;
using finch::document::DuplicatePolicy;
using finch::document::DuplicateReport;
using finch::document::SimHash64;

namespace {
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();
const DuplicateLimits broad{100, 100, 10000, 10000};

DuplicateCandidate candidate(
    std::uint64_t value, std::string source, std::optional<SimHash64> fingerprint) {
    return {DocumentId{value}, std::move(source), fingerprint};
}

// 断言失败且context等于给定值
bool fails(const std::vector<DuplicateCandidate> &input,
    DuplicatePolicy policy,
    const DuplicateLimits &limits,
    std::string_view context) {
    auto r = decide_duplicates(input, policy, limits);
    return !r && r.error().context == context;
}
} // namespace

int main() {
    // 1. 默认阈值3，空输入成功
    {
        CHECK(DuplicatePolicy{}.max_hamming_distance == 3);
        auto empty = decide_duplicates({}, {}, broad);
        CHECK(empty);
        CHECK(empty.value().counts.input == 0);
        CHECK(empty.value().counts.comparisons == 0);
        CHECK(empty.value().policy.max_hamming_distance == 3);
    }

    // 2. 非传递：A=0、B=7（距A 3）、C=63（距B 3、距A 6）；B被丢弃后C必须保留
    {
        const std::vector<DuplicateCandidate> chain{candidate(80, "a", SimHash64{0}),
            candidate(2, "b", SimHash64{7}),
            candidate(0, "c", SimHash64{63})};
        auto chained = decide_duplicates(chain, {}, broad);
        CHECK(chained);
        const auto &r = chained.value();
        CHECK(r.counts.kept == 2 && r.counts.duplicates == 1 && r.counts.comparisons == 2);
        CHECK(r.decisions[1].disposition == DuplicateDisposition::duplicate);
        CHECK(r.decisions[1].match && r.decisions[1].match->retained_id == DocumentId{80});
        CHECK(r.decisions[1].match->distance == 3);
        CHECK(r.decisions[2].disposition == DuplicateDisposition::kept);
    }

    // 3. 同时命中多个已保留文档：取最早命中的，而不是距离最近的
    {
        auto multi = std::vector<DuplicateCandidate>{candidate(80, "a", SimHash64{0}),
            candidate(2, "b", SimHash64{15}),
            candidate(0, "c", SimHash64{7})};
        auto matched = decide_duplicates(multi, {}, broad);
        CHECK(matched);
        const auto &r = matched.value();
        CHECK(r.decisions[2].match && r.decisions[2].match->retained_id == DocumentId{80});
        CHECK(r.decisions[2].match->distance == 3);
        CHECK(r.counts.comparisons == 2);
    }

    // 4. 全部阈值0到64与距离0到64的边界
    for (std::uint32_t threshold = 0; threshold <= 64; ++threshold) {
        for (std::uint32_t distance = 0; distance <= 64; ++distance) {
            const auto mask = distance == 64 ? maximum : (std::uint64_t{1} << distance) - 1;
            std::vector<DuplicateCandidate> pair{
                candidate(0, "a", SimHash64{0}), candidate(maximum, "b", SimHash64{mask})};
            auto result = decide_duplicates(pair, {threshold}, broad);
            CHECK(result);
            const auto &r = result.value();
            const bool duplicate = distance <= threshold;
            CHECK(r.decisions[1].disposition
                  == (duplicate ? DuplicateDisposition::duplicate : DuplicateDisposition::kept));
            CHECK(r.counts.kept == (duplicate ? 1U : 2U) && r.counts.comparisons == 1);
        }
    }

    // 5. 输入排列不影响规范来源顺序和结果
    {
        const std::vector<DuplicateCandidate> canonical{candidate(80, "a", SimHash64{0}),
            candidate(20, "b", SimHash64{15}),
            candidate(90, "d", SimHash64{7}),
            candidate(0, "c", std::nullopt),
            candidate(40, "e", std::nullopt),
            candidate(60, "f", SimHash64{maximum})};
        std::array<unsigned, 6> order{0, 1, 2, 3, 4, 5};
        do {
            std::vector<DuplicateCandidate> shuffled;
            for (const auto i : order) {
                shuffled.push_back(canonical[i]);
            }
            auto r = decide_duplicates(shuffled, {}, broad);
            CHECK(r);
            CHECK(r.value().counts.kept == 3 && r.value().counts.duplicates == 1
                  && r.value().counts.no_features == 2 && r.value().counts.comparisons == 4);
        } while (std::next_permutation(order.begin(), order.end()));
    }

    // 6. 无特征不会因阈值64变成重复
    {
        std::vector<DuplicateCandidate> nulls{
            candidate(1, "a", std::nullopt), candidate(2, "b", std::nullopt)};
        auto r = decide_duplicates(nulls, {64}, {2, 1, 2, 1});
        CHECK(r);
        CHECK(r.value().counts.no_features == 2 && r.value().counts.kept == 0
              && r.value().counts.duplicates == 0 && r.value().counts.comparisons == 0);
    }

    // 7. 失败诊断
    {
        const std::vector<DuplicateCandidate> chain{candidate(80, "a", SimHash64{0}),
            candidate(2, "b", SimHash64{7}),
            candidate(0, "c", SimHash64{63})};
        CHECK(fails(chain, {65}, broad, "duplicate.policy"));
        CHECK(fails({}, {}, {0, 1, 1, 1}, "duplicate.limits"));
        CHECK(fails({}, {}, {1, 0, 1, 1}, "duplicate.limits"));
        CHECK(fails({}, {}, {1, 1, 0, 1}, "duplicate.limits"));
        CHECK(fails({}, {}, {1, 1, 1, 0}, "duplicate.limits"));
        CHECK(fails(chain, {}, {2, 1, 3, 2}, "duplicate.documents"));
        CHECK(fails(
            {candidate(1, "aa", std::nullopt)}, {}, {1, 1, 2, 1}, "duplicate.source_path_bytes"));
        CHECK(fails(chain, {}, {3, 1, 2, 2}, "duplicate.total_source_path_bytes"));
        CHECK(fails(chain, {}, {3, 1, 3, 1}, "duplicate.comparisons"));

        // 比较预算按实际工作量，而不是最坏两两比较
        auto exact = decide_duplicates(chain, {}, {3, 1, 3, 2});
        CHECK(exact && exact.value().counts.comparisons == 2);

        for (const std::string &path : {"", "/a", ".", "..", "a/", "a//b", "a/./b", "a/../b"}) {
            CHECK(fails({candidate(1, path, std::nullopt)}, {}, broad, "duplicate.source"));
        }
        CHECK(fails(
            {candidate(1, std::string("a\0b", 3), std::nullopt)}, {}, broad, "duplicate.source"));

        std::vector<DuplicateCandidate> duplicate_ids{
            candidate(1, "a", std::nullopt), candidate(1, "b", std::nullopt)};
        CHECK(fails(duplicate_ids, {}, broad, "duplicate.doc_id"));

        std::vector<DuplicateCandidate> duplicate_sources{
            candidate(1, "a", std::nullopt), candidate(2, "a", std::nullopt)};
        CHECK(fails(duplicate_sources, {}, broad, "duplicate.source"));
    }

    // 8. 结果拥有来源字符串；输入修改不影响报告
    {
        auto mutable_input = std::vector<DuplicateCandidate>{
            candidate(80, "a", SimHash64{0}), candidate(2, "b", SimHash64{7})};
        auto result = decide_duplicates(mutable_input, {}, broad);
        CHECK(result);
        mutable_input[0].source = "changed";
        CHECK(result.value().decisions[0].source == "a");
    }

    std::cout << "ok\n";
    return 0;
}
