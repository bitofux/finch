/*
 * PROJECT : FINCH
 * FILE    : test_posting.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>

#include <finch/index/posting.hpp>

using finch::base::DocumentId;
using finch::index::Posting;
using finch::index::PostingList;
using finch::index::PostingListLimits;
using finch::index::validate_posting_list;

namespace {
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();

Posting posting(std::uint64_t document, std::uint64_t tf = 1) {
    return Posting::from_count(DocumentId{document}, tf).value();
}
} // namespace

int main() {
    // 1. 完整值域：文档ID 0 和 UINT64_MAX、次数 1 和 UINT64_MAX
    for (const std::uint64_t document : {std::uint64_t{0}, std::uint64_t{7}, maximum}) {
        for (const std::uint64_t count : {std::uint64_t{1}, std::uint64_t{maximum - 1}, maximum}) {
            auto result = Posting::from_count(DocumentId{document}, count);
            CHECK(result);
            CHECK(result.value().document_id() == DocumentId{document});
            CHECK(result.value().term_frequency() == count);
        }
    }

    // 2. 非正次数拒绝
    for (const std::int64_t count : {std::int64_t{-7}, std::int64_t{-1}, std::int64_t{0}}) {
        auto result = Posting::from_count(DocumentId{0}, count);
        CHECK(!result && result.error().context == "posting.tf");
    }
    CHECK(!Posting::from_count(DocumentId{maximum}, std::uint64_t{0}));

    // 3. 复制、移动与相等比较
    {
        auto original = posting(7, maximum);
        auto copied = original;
        auto moved = std::move(original);
        CHECK(original == copied && moved == copied);

        auto assigned = posting(42, 1);
        assigned = copied;
        CHECK(assigned == copied);
        assigned = std::move(moved);
        CHECK(assigned == copied && moved == copied);
        CHECK(posting(7, 1) != posting(7, 2) && posting(7, 1) != posting(8, 1));
    }

    // 4. validate_posting_list：预算与严格递增
    {
        CHECK(!validate_posting_list({}, {}));
        CHECK(validate_posting_list({}, {1}));

        const PostingList exact{
            posting(0, maximum), posting(7, maximum), posting(maximum, maximum)};
        CHECK(validate_posting_list(exact, {3}));
        auto too_many = validate_posting_list(exact, {2});
        CHECK(!too_many && too_many.error().context == "posting.size");

        auto reversed = validate_posting_list({posting(7), posting(0)}, {2});
        CHECK(!reversed && reversed.error().context == "posting.order");

        auto duplicate = validate_posting_list({posting(7, 1), posting(7, maximum)}, {2});
        CHECK(!duplicate && duplicate.error().context == "posting.order");

        auto late = validate_posting_list({posting(0), posting(7), posting(7)}, {3});
        CHECK(!late && late.error().context == "posting.order");
        CHECK(!late && late.error().message.find("posting 2") != std::string::npos);
    }

    std::cout << "ok\n";
    return 0;
}
