/*
 * PROJECT : FINCH
 * FILE    : term_frequency.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 单文档词频统计
 */

#ifndef TERM_FREQUENCY_HPP
#define TERM_FREQUENCY_HPP

#include <cstdint>
#include <functional>
#include <map>
#include <string>

#include <finch/base/result.hpp>
#include <finch/text/stop_words.hpp>
#include <finch/text/tokenizer.hpp>

namespace finch::text {

/**
 * 词到出现次数的映射，按词的UTF-8字节序排列，遍历顺序确定。
 */
using FrequencyTable = std::map<std::string, std::uint64_t, std::less<>>;

/**
 * 单个文档过滤后的词频。
 */
struct DocumentTermFrequencies final {
    FrequencyTable terms;           // 每个词在该文档中的实际出现次数，不是布尔含词或文档频率
    std::uint64_t total_tokens = 0; // 必须等于terms所有次数之和，空表只允许为零
};

/**
 * 一次分析的结果：过滤后的序列和与之精确一致的词频。
 */
struct TokenAnalysis final {
    TokenSequence tokens;       // 停用词过滤后的完整序列，保留重复，拥有存储
    DocumentTermFrequencies tf; // 与tokens精确一致的统计
};

/**
 * 词频分析的七项预算，均须为正数，等于上限合法。
 */
struct TokenAnalysisLimits final {
    std::uint64_t max_input_tokens = 0;     // 输入token条数，包括会被过滤的词
    std::uint64_t max_input_bytes = 0;      // 输入token的字节总和
    std::uint64_t max_token_bytes = 0;      // 任一输入token的字节数，停用词也检查
    std::uint64_t max_output_tokens = 0;    // 保留序列的条数，重复逐次计入
    std::uint64_t max_output_bytes = 0;     // 保留序列的字节总和，重复逐次计入
    std::uint64_t max_distinct_terms = 0;   // 词频表中不重复的词数
    std::uint64_t max_vocabulary_bytes = 0; // 词频表中不重复词键的字节总和
};

/**
 * 严格校验全部输入token，过滤停用词，返回保留序列和单文档词频。
 * 不对token做任何规范化；失败时不返回部分结果。
 */
[[nodiscard]] base::Result<TokenAnalysis> analyze_tokens(
    const TokenSequence &input, const StopWords &stopwords, const TokenAnalysisLimits &limits);

} // namespace finch::text

#endif // TERM_FREQUENCY_HPP
