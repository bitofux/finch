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

// 校验推荐累计表中的词键是合法UTF-8且不含NUL
base::Result<void> check_recommendation_term(std::string_view word) {
    const auto invalid = utf8::find_invalid(word.begin(), word.end());
    if (invalid != word.end()) {
        return fail<void>("recommendation.utf8",
            "invalid UTF-8 at byte " + std::to_string(invalid - word.begin()));
    }

    const auto nul = word.find('\0');
    if (nul != word.npos) {
        return fail<void>("recommendation.nul", "NUL at byte " + std::to_string(nul));
    }

    return base::Result<void>::success();
}

// 校验一份词频表符合推荐预算与自洽规则，返回不重复词键的字节总和
base::Result<std::uint64_t> validate_recommendation_table(
    const FrequencyTable &table, std::uint64_t total, const RecommendationLimits &limits) {
    if (table.size() > limits.max_distinct_terms) {
        return fail<std::uint64_t>(
            "recommendation.distinct_terms", "table exceeds unique term budget");
    }

    for (const auto &entry : table) {
        auto valid = check_recommendation_term(entry.first);
        if (!valid) {
            return base::Result<std::uint64_t>::failure(std::move(valid).error());
        }
    }

    std::uint64_t sum = 0;
    std::uint64_t bytes = 0;
    for (const auto &entry : table) {
        if (entry.first.empty() || has_space(entry.first)) {
            return fail<std::uint64_t>(
                "recommendation.term", "term must be nonempty without whitespace");
        }
        if (entry.second == 0) {
            return fail<std::uint64_t>(
                "recommendation.table", "table frequencies must be positive");
        }
        if (entry.first.size() > limits.max_term_bytes) {
            return fail<std::uint64_t>("recommendation.term_bytes", "term exceeds byte budget");
        }
        if (entry.first.size() > limits.max_vocabulary_bytes - bytes) {
            return fail<std::uint64_t>(
                "recommendation.vocabulary_bytes", "table keys exceed byte budget");
        }
        bytes += entry.first.size();
        if (entry.second > std::numeric_limits<std::uint64_t>::max() - sum) {
            return fail<std::uint64_t>(
                "recommendation.overflow", "term frequency sum overflows uint64");
        }
        sum += entry.second;
    }

    if (sum != total) {
        return fail<std::uint64_t>("recommendation.table", "table sum differs from total_tokens");
    }
    if (total > limits.max_total_tokens) {
        return fail<std::uint64_t>(
            "recommendation.total_tokens", "table exceeds total occurrence budget");
    }

    return base::Result<std::uint64_t>::success(bytes);
}

// 五项预算都必须为正数
bool recommendation_limits_valid(const RecommendationLimits &limits) noexcept {
    return limits.max_documents && limits.max_distinct_terms && limits.max_term_bytes
           && limits.max_vocabulary_bytes && limits.max_total_tokens;
}

// 累计后的两个计数
struct AccumulationCounts {
    std::uint64_t documents;    // 累计交付文档次数
    std::uint64_t total_tokens; // 累计出现次数
};

// 校验单文档词频并计算累计后的文档次数与总出现次数
base::Result<AccumulationCounts> next_counts(const RecommendationFrequencies &current,
    const DocumentTermFrequencies &document,
    const RecommendationLimits &limits) {
    auto valid = validate_recommendation_table(document.terms, document.total_tokens, limits);
    if (!valid) {
        return base::Result<AccumulationCounts>::failure(std::move(valid).error());
    }

    if (current.documents == std::numeric_limits<std::uint64_t>::max()) {
        return fail<AccumulationCounts>(
            "recommendation.overflow", "document count overflows uint64");
    }
    const auto documents = current.documents + 1;
    if (documents > limits.max_documents) {
        return fail<AccumulationCounts>(
            "recommendation.documents", "document count exceeds budget");
    }

    if (document.total_tokens > std::numeric_limits<std::uint64_t>::max() - current.total_tokens) {
        return fail<AccumulationCounts>(
            "recommendation.overflow", "total token count overflows uint64");
    }
    const auto total = current.total_tokens + document.total_tokens;
    if (total > limits.max_total_tokens) {
        return fail<AccumulationCounts>(
            "recommendation.total_tokens", "cumulative occurrences exceed budget");
    }

    return base::Result<AccumulationCounts>::success({documents, total});
}

// 把一份单文档词频合并进累计表；只修改调用方准备的局部输出
base::Result<void> merge_document(RecommendationFrequencies &output,
    const DocumentTermFrequencies &document,
    AccumulationCounts counts,
    const RecommendationLimits &limits,
    std::uint64_t &bytes) {
    for (const auto &entry : document.terms) {
        auto found = output.terms.find(entry.first);
        if (found == output.terms.end()) {
            if (output.terms.size() == limits.max_distinct_terms) {
                return fail<void>(
                    "recommendation.distinct_terms", "merged unique term count exceeds budget");
            }
            if (entry.first.size() > limits.max_vocabulary_bytes - bytes) {
                return fail<void>(
                    "recommendation.vocabulary_bytes", "merged unique term bytes exceed budget");
            }
            bytes += entry.first.size();
            output.terms.insert(entry);
        } else {
            if (entry.second > std::numeric_limits<std::uint64_t>::max() - found->second) {
                return fail<void>("recommendation.overflow", "term frequency overflows uint64");
            }
            found->second += entry.second;
        }
    }

    output.documents = counts.documents;
    output.total_tokens = counts.total_tokens;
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

base::Result<RecommendationFrequencies> accumulate_recommendation(
    const RecommendationFrequencies &current,
    const DocumentTermFrequencies &document,
    const RecommendationLimits &limits) {
    // 1. 五项预算必须为正
    if (!recommendation_limits_valid(limits)) {
        return fail<RecommendationFrequencies>(
            "recommendation.limits", "five positive accumulation limits required");
    }

    // 2. 校验已有累计表
    auto current_valid = validate_recommendation_table(current.terms, current.total_tokens, limits);
    if (!current_valid) {
        return base::Result<RecommendationFrequencies>::failure(std::move(current_valid).error());
    }
    if (current.documents == 0 && !current.terms.empty()) {
        return fail<RecommendationFrequencies>(
            "recommendation.table", "nonempty corpus requires a document count");
    }
    if (current.documents > limits.max_documents) {
        return fail<RecommendationFrequencies>(
            "recommendation.documents", "existing document count exceeds budget");
    }

    // 3. 校验新文档词频并计算累计后的计数
    auto counts = next_counts(current, document, limits);
    if (!counts) {
        return base::Result<RecommendationFrequencies>::failure(std::move(counts).error());
    }

    // 4. 在副本上合并，失败时不影响输入
    RecommendationFrequencies output = current;
    std::uint64_t bytes = current_valid.value();
    auto merged = merge_document(output, document, counts.value(), limits, bytes);
    if (!merged) {
        return base::Result<RecommendationFrequencies>::failure(std::move(merged).error());
    }

    return base::Result<RecommendationFrequencies>::success(std::move(output));
}

base::Result<RecommendationFrequencies> accumulate_recommendation_batch(
    const std::vector<DocumentTermFrequencies> &documents, const RecommendationLimits &limits) {
    // 1. 五项预算必须为正
    if (!recommendation_limits_valid(limits)) {
        return fail<RecommendationFrequencies>(
            "recommendation.limits", "five positive accumulation limits required");
    }

    // 2. 从空累计开始，按输入顺序逐篇累计
    RecommendationFrequencies output;
    std::uint64_t bytes = 0;
    for (const auto &document : documents) {
        auto counts = next_counts(output, document, limits);
        if (!counts) {
            return base::Result<RecommendationFrequencies>::failure(std::move(counts).error());
        }

        auto merged = merge_document(output, document, counts.value(), limits, bytes);
        if (!merged) {
            return base::Result<RecommendationFrequencies>::failure(std::move(merged).error());
        }
    }

    return base::Result<RecommendationFrequencies>::success(std::move(output));
}

} // namespace finch::text
