/*
 * PROJECT : FINCH
 * FILE    : posting.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 倒排项 
 */

#include <finch/index/posting.hpp>

#include <cstdint>
#include <string>

namespace finch::index {

base::Result<void> validate_posting_list(
    const PostingList &postings, const PostingListLimits &limits) {
    // 1. 条数预算必须为正
    if (limits.max_postings == 0) {
        return base::Result<void>::failure({"posting limit must be positive", "posting.limits"});
    }

    // 2. 条数不超过预算
    if (static_cast<std::uint64_t>(postings.size()) > limits.max_postings) {
        return base::Result<void>::failure({"posting list exceeds count limit", "posting.size"});
    }

    // 3. DocumentId必须严格递增
    for (std::size_t i = 1; i < postings.size(); ++i) {
        if (!(postings[i - 1].document_id() < postings[i].document_id())) {
            return base::Result<void>::failure(
                {"document IDs must increase strictly at posting " + std::to_string(i),
                    "posting.order"});
        }
    }

    return base::Result<void>::success();
}

} // namespace finch::index
