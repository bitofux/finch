/*
 * PROJECT : FINCH
 * FILE    : ranking.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : TF-IDF余弦排序 
 */

#include <finch/query/ranking.hpp>

#include <algorithm>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace finch::query {
namespace {

using Output = base::Result<RankedDocuments>;

Output fail(std::string context, std::string message) {
    return Output::failure({std::move(message), std::move(context)});
}

// 查询中的一个已知维度：词项、归一化后的查询权重、对应Posting列表和文档权重
struct Dimension final {
    finch::base::TermId term;                  // 本索引局部词项编号
    double weight;                             // 先为 TF*IDF，再原地替换为单位查询权重
    const finch::index::PostingList *postings; // 与weights逐位置对齐
    const std::vector<double> *weights;        // 所属WeightedIndex的归一化文档权重
};

static_assert(std::numeric_limits<double>::is_iec559 && std::numeric_limits<double>::digits == 53
                  && std::numeric_limits<double>::max_exponent == 1024,
    "ranking requires IEEE754 binary64");

} // namespace

base::Result<RankedDocuments> rank_candidates(
    const Query &query, const finch::index::WeightedIndex &index, const RankingLimits &limits) {
    const auto &budget = limits.candidates;

    // 1. 四项预算必须为正
    if (!budget.max_query_terms || !budget.max_postings || !budget.max_candidates
        || !limits.max_score_pairs) {
        return fail("ranking.limits", "candidate and score budgets must be positive");
    }

    // 2. 余弦计算要求默认舍入模式
    if (std::fegetround() != FE_TONEAREST) {
        return fail("ranking.rounding", "ranking requires FE_TONEAREST");
    }

    const auto &raw = index.raw_index();

    // 3. 内部召回完整候选；候选错误原样返回
    auto candidates = collect_candidates(query, raw, budget);
    if (!candidates) {
        return Output::failure(std::move(candidates).error());
    }
    if (candidates.value().empty()) {
        return Output::success({});
    }

    // 4. 统计已知查询词数，并检查 C*T 评分工作预算；先除法避免乘法溢出
    std::uint64_t known = 0;
    for (const auto &term : query.frequencies().terms) {
        if (raw.lexicon().find(term.first)) {
            ++known;
        }
    }
    if (known == 0 || candidates.value().size() > limits.max_score_pairs / known) {
        return fail("ranking.work", "candidate and query dimension pairs exceed budget");
    }

    // 5. 为每个已知查询词构建维度：TF * IDF
    std::vector<Dimension> dimensions;
    dimensions.reserve(static_cast<std::size_t>(known));
    for (const auto &term : query.frequencies().terms) {
        const auto id = raw.lexicon().find(term.first);
        if (!id) {
            continue;
        }
        const double weight =
            static_cast<double>(term.second) * *index.inverse_document_frequency(*id);
        if (!std::isfinite(weight) || weight <= 0.0) {
            return fail("ranking.numeric", "query TF-IDF must be positive and finite");
        }
        dimensions.push_back({*id, weight, raw.postings(*id), index.weights(*id)});
    }

    // 6. 按TermId升序排列维度，再按此顺序用hypot计算查询范数并归一化
    std::sort(dimensions.begin(), dimensions.end(), [](const auto &a, const auto &b) {
        return a.term < b.term;
    });
    double norm = 0.0;
    for (const auto &dimension : dimensions) {
        norm = std::hypot(norm, dimension.weight);
    }
    if (!std::isfinite(norm) || norm <= 0.0) {
        return fail("ranking.numeric", "query norm must be positive and finite");
    }
    for (auto &dimension : dimensions) {
        dimension.weight /= norm;
    }

    // 7. 对每个候选文档计算与单位查询向量的点积
    RankedDocuments result;
    result.reserve(candidates.value().size());
    for (const auto document : candidates.value()) {
        double score = 0.0;
        for (const auto &dimension : dimensions) {
            const auto &postings = *dimension.postings;
            const auto it = std::lower_bound(postings.begin(),
                postings.end(),
                document,
                [](const auto &posting, finch::base::DocumentId key) {
                    return posting.document_id() < key;
                });
            if (it != postings.end() && it->document_id() == document) {
                const auto position = static_cast<std::size_t>(it - postings.begin());
                score += dimension.weight * (*dimension.weights)[position];
            }
        }
        if (!std::isfinite(score) || score <= 0.0) {
            return fail("ranking.numeric", "hit document score must be positive and finite");
        }
        // 数学上界为1，固定次序浮点求和可能略超，只夹上界
        result.push_back({document, std::min(1.0, score)});
    }

    // 8. 完整排序：分数降序，精确同分按DocumentId升序
    std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
        return a.score != b.score ? a.score > b.score : a.document_id < b.document_id;
    });

    return Output::success(std::move(result));
}

} // namespace finch::query
