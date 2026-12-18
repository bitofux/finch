/*
 * PROJECT : FINCH
 * FILE    : term_frequency.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 单文档词频统计 
 */

#include <finch/text/term_frequency.hpp>

#include <limits>
#include <string>
#include <utility>

#include <utf8.h>

#include <finch/base/unicode.hpp>

namespace finch::text {
namespace {

template <typename T>
base::Result<T> fail(std::string context, std::string message) {
    return base::Result<T>::failure({std::move(message), std::move(context)});
}

// 判断token里是否含有Unicode空白
bool has_space(std::string_view word) {
    auto current = word.begin();
    while (current != word.end()) {
        if (base::is_white_space(utf8::next(current, word.end()))) {
            return true;
        }
    }
    return false;
}

// 校验一个token是合法UTF-8且不含NUL，index用于诊断
base::Result<void> check_encoding(std::string_view bytes, std::size_t index) {
    const auto invalid = utf8::find_invalid(bytes.begin(), bytes.end());
    if (invalid != bytes.end()) {
        return fail<void>("frequency.utf8",
            "token " + std::to_string(index) + " invalid UTF-8 at byte "
                + std::to_string(invalid - bytes.begin()));
    }

    const auto nul = bytes.find('\0');
    if (nul != bytes.npos) {
        return fail<void>("frequency.nul",
            "token " + std::to_string(index) + " NUL at byte " + std::to_string(nul));
    }

    return base::Result<void>::success();
}

// 输入序列的整体预算、编码和逐词形态校验；全部通过才开始统计
base::Result<void> validate_input(const TokenSequence &input, const TokenAnalysisLimits &limits) {
    if (input.size() > limits.max_input_tokens) {
        return fail<void>("frequency.input_tokens", "input token count exceeds budget");
    }

    std::uint64_t input_bytes = 0;
    for (const auto &token : input) {
        if (token.size() > limits.max_input_bytes - input_bytes) {
            return fail<void>("frequency.input_bytes", "input token bytes exceed budget");
        }
        input_bytes += token.size();
    }

    for (std::size_t i = 0; i < input.size(); ++i) {
        auto valid = check_encoding(input[i], i);
        if (!valid) {
            return valid;
        }
    }

    for (const auto &token : input) {
        if (token.empty() || has_space(token)) {
            return fail<void>("frequency.token", "token must be nonempty without whitespace");
        }
        if (token.size() > limits.max_token_bytes) {
            return fail<void>("frequency.token_bytes", "input token exceeds byte budget");
        }
    }

    return base::Result<void>::success();
}

// 把一个保留词计入输出，受输出预算和词表预算约束
base::Result<void> count_token(const std::string &token,
    const TokenAnalysisLimits &limits,
    TokenAnalysis &output,
    std::uint64_t &output_bytes,
    std::uint64_t &vocabulary_bytes) {
    if (output.tokens.size() == limits.max_output_tokens) {
        return fail<void>("frequency.output_tokens", "retained token count exceeds budget");
    }
    if (token.size() > limits.max_output_bytes - output_bytes) {
        return fail<void>("frequency.output_bytes", "retained token bytes exceed budget");
    }
    output_bytes += token.size();

    auto found = output.tf.terms.find(token);
    if (found == output.tf.terms.end()) {
        // 第一次出现：检查词表预算后插入
        if (output.tf.terms.size() == limits.max_distinct_terms) {
            return fail<void>("frequency.distinct_terms", "unique term count exceeds budget");
        }
        if (token.size() > limits.max_vocabulary_bytes - vocabulary_bytes) {
            return fail<void>("frequency.vocabulary_bytes", "unique term bytes exceed budget");
        }
        vocabulary_bytes += token.size();
        output.tf.terms.emplace(token, 1);
    } else {
        // 重复出现：次数加一，先防止uint64溢出
        if (found->second == std::numeric_limits<std::uint64_t>::max()) {
            return fail<void>("frequency.overflow", "term frequency overflows uint64");
        }
        ++found->second;
    }

    if (output.tf.total_tokens == std::numeric_limits<std::uint64_t>::max()) {
        return fail<void>("frequency.overflow", "total token count overflows uint64");
    }
    ++output.tf.total_tokens;
    output.tokens.push_back(token);
    return base::Result<void>::success();
}

} // namespace

base::Result<TokenAnalysis> analyze_tokens(
    const TokenSequence &input, const StopWords &stopwords, const TokenAnalysisLimits &limits) {
    // 1. 七项预算必须为正
    if (limits.max_input_tokens == 0 || limits.max_input_bytes == 0 || limits.max_token_bytes == 0
        || limits.max_output_tokens == 0 || limits.max_output_bytes == 0
        || limits.max_distinct_terms == 0 || limits.max_vocabulary_bytes == 0) {
        return fail<TokenAnalysis>("frequency.limits", "seven positive analysis limits required");
    }

    // 2. 先完整校验输入，通过后才开始统计
    auto valid = validate_input(input, limits);
    if (!valid) {
        return base::Result<TokenAnalysis>::failure(std::move(valid).error());
    }

    // 3. 逐词过滤停用词并统计
    TokenAnalysis output;
    std::uint64_t output_bytes = 0;
    std::uint64_t vocabulary_bytes = 0;
    for (const auto &token : input) {
        if (stopwords.contains(token)) {
            continue;
        }

        auto counted = count_token(token, limits, output, output_bytes, vocabulary_bytes);
        if (!counted) {
            return base::Result<TokenAnalysis>::failure(std::move(counted).error());
        }
    }

    return base::Result<TokenAnalysis>::success(std::move(output));
}

} // namespace finch::text
