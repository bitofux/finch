/*
 * PROJECT : FINCH
 * FILE    : duplicate_decision.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : SimHash去重决策 
 */

#include <finch/document/duplicate_decision.hpp>

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace finch::document {
namespace {

using ReportResult = base::Result<DuplicateReport>;

ReportResult failure(std::string message, std::string context) {
    return ReportResult::failure({std::move(message), std::move(context)});
}

// 来源路径必须是相对路径，不含NUL、空段、.和..
bool valid_source(std::string_view path) noexcept {
    if (path.empty() || path.front() == '/' || path.find('\0') != std::string_view::npos) {
        return false;
    }
    std::size_t begin = 0;
    while (begin < path.size()) {
        const auto end = path.find('/', begin);
        const auto part = path.substr(begin, end == std::string_view::npos ? end : end - begin);
        if (part.empty() || part == "." || part == "..") {
            return false;
        }
        if (end == std::string_view::npos) {
            return true;
        }
        begin = end + 1;
    }
    return false;
}

// 校验候选预算、来源路径格式与身份唯一性，并按来源路径排好序
base::Result<std::vector<const DuplicateCandidate *>> validate_and_order(
    const std::vector<DuplicateCandidate> &candidates, const DuplicateLimits &limits) {
    using Ordered = base::Result<std::vector<const DuplicateCandidate *>>;

    if (candidates.size() > limits.max_documents) {
        return Ordered::failure({"candidate count exceeds budget", "duplicate.documents"});
    }

    std::uint64_t source_bytes = 0;
    std::set<base::DocumentId> ids;
    std::vector<const DuplicateCandidate *> ordered;
    ordered.reserve(candidates.size());

    for (const auto &candidate : candidates) {
        // 1. 单个来源路径字节预算
        const auto size = static_cast<std::uint64_t>(candidate.source.size());
        if (size > limits.max_source_path_bytes) {
            return Ordered::failure({"source path exceeds budget", "duplicate.source_path_bytes"});
        }

        // 2. 来源路径字节总和预算
        if (size > limits.max_total_source_path_bytes - source_bytes) {
            return Ordered::failure(
                {"total source bytes exceed budget", "duplicate.total_source_path_bytes"});
        }
        source_bytes += size;

        // 3. 来源路径格式
        if (!valid_source(candidate.source)) {
            return Ordered::failure({"invalid relative source identifier", "duplicate.source"});
        }

        // 4. 文档身份唯一
        if (!ids.insert(candidate.doc_id).second) {
            return Ordered::failure({"duplicate document identity", "duplicate.doc_id"});
        }

        ordered.push_back(&candidate);
    }

    // 5. 按来源路径排序；文本字节比较，不做路径规范化
    std::sort(ordered.begin(), ordered.end(), [](const auto *lhs, const auto *rhs) {
        return lhs->source < rhs->source;
    });

    // 6. 来源路径唯一
    for (std::size_t i = 1; i < ordered.size(); ++i) {
        if (ordered[i - 1]->source == ordered[i]->source) {
            return Ordered::failure({"duplicate source position", "duplicate.source"});
        }
    }
    return Ordered::success(std::move(ordered));
}

} // namespace

base::Result<DuplicateReport> decide_duplicates(const std::vector<DuplicateCandidate> &candidates,
    DuplicatePolicy policy,
    const DuplicateLimits &limits) {
    // 1. 策略与预算校验
    if (policy.max_hamming_distance > 64) {
        return failure("threshold must be in 0..64", "duplicate.policy");
    }
    if (limits.max_documents == 0 || limits.max_source_path_bytes == 0
        || limits.max_total_source_path_bytes == 0 || limits.max_comparisons == 0) {
        return failure("all duplicate budgets must be positive", "duplicate.limits");
    }

    // 2. 预检并按来源路径排序
    auto ordered = validate_and_order(candidates, limits);
    if (!ordered) {
        return ReportResult::failure(std::move(ordered).error());
    }

    // 3. 逐个候选判定，只与保留集合中的文档比较
    DuplicateReport report{policy, {}, {}};
    report.counts.input = candidates.size();
    report.decisions.reserve(candidates.size());

    std::vector<const DuplicateCandidate *> retained;
    retained.reserve(candidates.size());

    for (const auto *candidate : ordered.value()) {
        DuplicateDecision decision{
            candidate->doc_id, candidate->source, DuplicateDisposition::no_features, std::nullopt};

        // 没有指纹：不进入保留集合
        if (!candidate->fingerprint) {
            ++report.counts.no_features;
            report.decisions.push_back(std::move(decision));
            continue;
        }

        // 与已保留文档逐一比较，命中第一个就停止；比较前检查比较预算
        for (const auto *earlier : retained) {
            if (report.counts.comparisons == limits.max_comparisons) {
                return failure("fingerprint comparison budget exhausted", "duplicate.comparisons");
            }
            ++report.counts.comparisons;

            const auto distance = hamming_distance(*candidate->fingerprint, *earlier->fingerprint);
            if (distance <= policy.max_hamming_distance) {
                decision.match = DuplicateMatch{earlier->doc_id, distance};
                break;
            }
        }

        if (decision.match) {
            decision.disposition = DuplicateDisposition::duplicate;
            ++report.counts.duplicates;
        } else {
            decision.disposition = DuplicateDisposition::kept;
            retained.push_back(candidate);
            ++report.counts.kept;
        }

        report.decisions.push_back(std::move(decision));
    }

    return ReportResult::success(std::move(report));
}

} // namespace finch::document
