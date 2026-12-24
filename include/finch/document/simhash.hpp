/*
 * PROJECT : FINCH
 * FILE    : simhash.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-24
 * BRIEF   : SimHash指纹
 */

#ifndef SIMHASH_HPP
#define SIMHASH_HPP

#include <cstdint>
#include <optional>

#include <finch/base/result.hpp>
#include <finch/text/term_frequency.hpp>

namespace finch::document {

// 固定特征、哈希、投票与平票规则的版本号
inline constexpr std::uint32_t simhash_policy_versuon = 1;

// 64位SimHash指纹，所有位型包括0都合法
struct SimHash64 final {
    std::uint64_t bits = 0; // 指纹值，位0位最低位；0不是空文档哨兵
};

//SimHash的四项预算，均须为正数，等于上限合法。
struct SimHashLimits final {
    std::uint64_t max_distinct_terms = 0;   // 输入词频表中不重复的词数上限
    std::uint64_t max_term_bytes = 0;       // 任一UTF-8词键的字节数上限
    std::uint64_t max_vocabulary_bytes = 0; // 所有唯一词键的字节总和上限
    std::uint64_t max_total_tokens = 0;     // 所有正TF之和上限
};

// 对过滤后的单文档词频做64位加权投票，生成指纹；空词频表返回成功但是没有指纹
[[nodiscard]] base::Result<std::optional<SimHash64>> make_simhash(
    const finch::text::DocumentTermFrequencies &frequencies, const SimHashLimits &limits);

// 计算两个指纹不同的位数，范围0-64；不判断是否重复，也不内置阈值
[[nodiscard]] std::uint32_t hamming_distance(SimHash64 lhs, SimHash64 rhs) noexcept;

} // namespace finch::document

#endif // SIMHASH_HPP
