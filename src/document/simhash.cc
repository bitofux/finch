/*
 * PROJECT : FINCH
 * FILE    : simhash.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : SimHash指纹 
 */

#include <finch/document/simhash.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <utility>

#include <utf8.h>

#include <finch/base/unicode.hpp>
#include <finch/text/term_frequency.hpp>

namespace finch::document {
namespace {

using FingerprintResult = base::Result<std::optional<SimHash64>>;

FingerprintResult fail(std::string context, std::string message) {
    return FingerprintResult::failure({std::move(message), std::move(context)});
}

// 判断词键是否含有Unicode空白
bool has_space(std::string_view word) {
    auto cursor = word.begin();
    while (cursor != word.end()) {
        if (finch::base::is_white_space(utf8::next(cursor, word.end()))) {
            return true;
        }
    }
    return false;
}

// FNV-1a按UTF-8原字节哈希，再经fmix64扩散所有位
std::uint64_t word_hash(std::string_view word) noexcept {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char byte : word) {
        hash ^= static_cast<unsigned char>(byte);
        hash *= 1099511628211ULL;
    }
    hash ^= hash >> 33U;
    hash *= 0xff51afd7ed558ccdULL;
    hash ^= hash >> 33U;
    hash *= 0xc4ceb9fe1a85ec53ULL;
    hash ^= hash >> 33U;
    return hash;
}

// 校验词频表：预算、词键编码、词形、正次数与总和一致；成功返回总TF
base::Result<std::uint64_t> validate_table(
    const finch::text::DocumentTermFrequencies &frequencies, const SimHashLimits &limits) {
    using Total = base::Result<std::uint64_t>;
    const auto bad = [](std::string context, std::string message) {
        return Total::failure({std::move(message), std::move(context)});
    };

    // 1. 唯一词数与词键字节预算
    if (frequencies.terms.size() > limits.max_distinct_terms) {
        return bad("simhash.distinct_terms", "unique term count exceeds budget");
    }
    std::uint64_t bytes = 0;
    for (const auto &entry : frequencies.terms) {
        if (entry.first.size() > limits.max_term_bytes) {
            return bad("simhash.term_bytes", "term exceeds byte budget");
        }
        if (entry.first.size() > limits.max_vocabulary_bytes - bytes) {
            return bad("simhash.vocabulary_bytes", "unique term bytes exceed budget");
        }
        bytes += entry.first.size();
    }

    // 2. 所有词键必须是合法UTF-8且不含NUL
    std::size_t index = 0;
    for (const auto &entry : frequencies.terms) {
        const auto invalid = utf8::find_invalid(entry.first.begin(), entry.first.end());
        if (invalid != entry.first.end()) {
            return bad("simhash.utf8",
                "term " + std::to_string(index) + " invalid UTF-8 at byte "
                    + std::to_string(invalid - entry.first.begin()));
        }
        const auto nul = entry.first.find('\0');
        if (nul != entry.first.npos) {
            return bad("simhash.nul",
                "term " + std::to_string(index) + " NUL at byte " + std::to_string(nul));
        }
        ++index;
    }

    // 3. 词形、正次数与受检总和
    std::uint64_t total = 0;
    for (const auto &entry : frequencies.terms) {
        if (entry.first.empty() || has_space(entry.first)) {
            return bad("simhash.term", "term must be nonempty without whitespace");
        }
        if (entry.second == 0) {
            return bad("simhash.table", "term frequencies must be positive");
        }
        if (entry.second > std::numeric_limits<std::uint64_t>::max() - total) {
            return bad("simhash.overflow", "term frequency sum overflows uint64");
        }
        total += entry.second;
    }
    if (total != frequencies.total_tokens) {
        return bad("simhash.table", "term frequencies do not match total_tokens");
    }
    if (total > limits.max_total_tokens) {
        return bad("simhash.total_tokens", "total term frequencies exceed budget");
    }
    return Total::success(total);
}

} // namespace

base::Result<std::optional<SimHash64>> make_simhash(
    const finch::text::DocumentTermFrequencies &frequencies, const SimHashLimits &limits) {
    // 1. 四项预算必须为正
    if (limits.max_distinct_terms == 0 || limits.max_term_bytes == 0
        || limits.max_vocabulary_bytes == 0 || limits.max_total_tokens == 0) {
        return fail("simhash.limits", "four positive fingerprint limits required");
    }

    // 2. 校验输入词频表
    auto checked = validate_table(frequencies, limits);
    if (!checked) {
        return FingerprintResult::failure(std::move(checked).error());
    }
    const auto total = checked.value();

    // 3. 空词频表：成功但没有指纹
    if (frequencies.terms.empty()) {
        return base::Result<std::optional<SimHash64>>::success(std::nullopt);
    }

    // 4. 逐词对64位投票：哈希为1的位加上该词的TF票数
    std::array<std::uint64_t, 64> positive{};
    for (const auto &entry : frequencies.terms) {
        const auto hash = word_hash(entry.first);
        for (std::size_t bit = 0; bit < positive.size(); ++bit) {
            if ((hash & (std::uint64_t{1} << bit)) != 0) {
                positive[bit] += entry.second;
            }
        }
    }

    // 5. 多数位为1；票数相等为0
    SimHash64 output;
    for (std::size_t bit = 0; bit < positive.size(); ++bit) {
        if (positive[bit] > total - positive[bit]) {
            output.bits |= std::uint64_t{1} << bit;
        }
    }
    return base::Result<std::optional<SimHash64>>::success(output);
}

std::uint32_t hamming_distance(SimHash64 lhs, SimHash64 rhs) noexcept {
    auto different = lhs.bits ^ rhs.bits;
    std::uint32_t count = 0;
    while (different != 0) {
        different &= different - 1U;
        ++count;
    }
    return count;
}

} // namespace finch::document
