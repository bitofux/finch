/*
 * PROJECT : FINCH
 * FILE    : candidates.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : 候选文档召回 
 */

#include <finch/query/candidates.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace finch::query {
namespace {

using Output = base::Result<CandidateDocuments>;

Output fail(std::string context, std::string message) {
    return Output::failure({std::move(message), std::move(context)});
}

// OR 合并用的游标：当前列表和位置
struct Cursor final {
    const finch::index::PostingList *list; // 只在同步合并期间借用
    std::size_t position;                  // 当前游标位置
};

// 最小堆比较：当前文档 ID 更大的优先，使最小 DocumentId 在堆顶
bool later(const Cursor &a, const Cursor &b) {
    return (*b.list)[b.position].document_id() < (*a.list)[a.position].document_id();
}

} // namespace

base::Result<CandidateDocuments> collect_candidates(
    const Query &query, const finch::index::InvertedIndex &index, const CandidateLimits &limits) {
    // 1. 三项预算必须为正
    if (!limits.max_query_terms || !limits.max_postings || !limits.max_candidates) {
        return fail("candidate.limits", "candidate limits must be positive");
    }

    // 2. 移空查询不能参与匹配
    if (query.empty()) {
        return fail("candidate.query", "moved-from query cannot be matched");
    }

    // 3. 查询唯一词数预算
    const auto &terms = query.frequencies().terms;
    if (terms.size() > limits.max_query_terms) {
        return fail("candidate.terms", "query unique term count exceeds budget");
    }

    // 4. 把每个已知查询词映射到对应 Posting 列表，并在合并前检查完整列表预算
    std::vector<const finch::index::PostingList *> lists;
    bool has_unknown = false;
    std::uint64_t admitted = 0;

    for (const auto &term : terms) {
        const auto id = index.lexicon().find(term.first);
        if (!id) {
            has_unknown = true;
            continue;
        }
        const auto *list = index.postings(*id);
        // 先做减法比较，避免列表长度相加溢出
        if (list->size() > limits.max_postings - admitted) {
            return fail("candidate.postings", "known posting lists exceed budget");
        }
        admitted += static_cast<std::uint64_t>(list->size());
        lists.push_back(list);
    }

    // 5. 没有已知词，或 AND 模式遇到未知词：结果为空（预算已检查完）
    CandidateDocuments documents;
    if (lists.empty() || (query.mode() == QueryMode::all && has_unknown)) {
        return Output::success(std::move(documents));
    }

    // 6. 按模式合并
    if (query.mode() == QueryMode::all) {
        // AND：从最短列表出发，逐个文档在其余列表中二分查找
        const auto shortest =
            std::min_element(lists.begin(), lists.end(), [](const auto *a, const auto *b) {
                return a->size() < b->size();
            });

        for (const auto &posting : **shortest) {
            const auto document = posting.document_id();
            bool matches = true;

            for (const auto *list : lists) {
                if (list == *shortest) {
                    continue;
                }
                const auto it = std::lower_bound(list->begin(),
                    list->end(),
                    document,
                    [](const auto &item, finch::base::DocumentId key) {
                        return item.document_id() < key;
                    });
                if (it == list->end() || !(it->document_id() == document)) {
                    matches = false;
                    break;
                }
            }

            if (!matches) {
                continue;
            }
            if (documents.size() >= limits.max_candidates) {
                return fail("candidate.documents", "candidate document count exceeds budget");
            }
            documents.push_back(document);
        }
    } else {
        // OR：最小堆按 DocumentId 递增产出各列表并集，重复身份只保留一次
        std::vector<Cursor> heap;
        heap.reserve(lists.size());
        for (const auto *list : lists) {
            heap.push_back({list, 0});
        }
        std::make_heap(heap.begin(), heap.end(), later);

        while (!heap.empty()) {
            std::pop_heap(heap.begin(), heap.end(), later);
            auto cursor = heap.back();
            heap.pop_back();

            const auto document = (*cursor.list)[cursor.position].document_id();
            if (documents.empty() || !(documents.back() == document)) {
                if (documents.size() >= limits.max_candidates) {
                    return fail("candidate.documents", "candidate document count exceeds budget");
                }
                documents.push_back(document);
            }

            ++cursor.position;
            if (cursor.position < cursor.list->size()) {
                heap.push_back(cursor);
                std::push_heap(heap.begin(), heap.end(), later);
            }
        }
    }

    return Output::success(std::move(documents));
}

} // namespace finch::query
