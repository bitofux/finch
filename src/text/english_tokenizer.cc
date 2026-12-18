/*
 * PROJECT : FINCH
 * FILE    : english_tokenizer.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : 英文分词器 
 */

#include <finch/text/english_tokenizer.hpp>

#include <cstdint>
#include <string>
#include <utility>

#include <utf8.h>

namespace finch::text {
namespace {

// 判断字节是否属于ASCII字母或数字
bool word_byte(unsigned char byte) noexcept {
    return (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z')
           || (byte >= '0' && byte <= '9');
}

/*
 * 找出input中每个最大连续词段并交给consume；consume返回false则提前结束。
 * input已通过UTF-8校验，非ASCII序列的每个字节都>=128，不会误入词段。
 * 末尾的词段同样会交付，不依赖输入以分隔符结尾。
 */
template <typename Consume>
bool visit_words(std::string_view input, Consume consume) {
    std::size_t position = 0;
    while (position < input.size()) {
        // 跳过分隔符
        if (!word_byte(static_cast<unsigned char>(input[position]))) {
            ++position;
            continue;
        }

        // 向后扩展到词段结束
        const auto begin = position;
        do {
            ++position;
        } while (position < input.size() && word_byte(static_cast<unsigned char>(input[position])));

        if (!consume(input.substr(begin, position - begin))) {
            return false;
        }
    }
    return true;
}

base::Result<TokenSequence> failure(std::string message, std::string context) {
    return base::Result<TokenSequence>::failure({std::move(message), std::move(context)});
}

} // namespace

base::Result<TokenSequence> EnglishTokenizer::tokenize(
    std::string_view input, const TokenizationLimits &limits) const {
    // 1. 四项预算必须为正
    if (limits.max_input_bytes == 0 || limits.max_tokens == 0 || limits.max_token_bytes == 0
        || limits.max_output_bytes == 0) {
        return failure("tokenization requires four positive limits", "tokenizer.limits");
    }

    // 2. 输入大小
    if (static_cast<std::uint64_t>(input.size()) > limits.max_input_bytes) {
        return failure("tokenization input exceeds byte limit", "tokenizer.input_bytes");
    }

    // 3. 严格UTF-8，报告第一个非法序列的字节偏移
    const auto invalid = utf8::find_invalid(input.begin(), input.end());
    if (invalid != input.end()) {
        return failure("invalid UTF-8 sequence at byte " + std::to_string(invalid - input.begin()),
            "tokenizer.utf8");
    }

    // 4. 拒绝NUL
    const auto nul = input.find('\0');
    if (nul != input.npos) {
        return failure("NUL at byte " + std::to_string(nul), "tokenizer.nul");
    }

    // 5. 第一遍：统计词数和字节数，检查三项预算，不分配输出
    std::uint64_t count = 0;
    std::uint64_t bytes = 0;
    const char *failed_context = nullptr;
    const bool fits = visit_words(input, [&](std::string_view word) {
        const auto size = static_cast<std::uint64_t>(word.size());
        if (size > limits.max_token_bytes) {
            failed_context = "tokenizer.token_bytes";
            return false;
        }
        if (count == limits.max_tokens) {
            failed_context = "tokenizer.tokens";
            return false;
        }
        // 用减法比较，避免bytes + size溢出
        if (size > limits.max_output_bytes - bytes) {
            failed_context = "tokenizer.output_bytes";
            return false;
        }
        ++count;
        bytes += size;
        return true;
    });
    if (!fits) {
        return failure("token sequence exceeds limit", failed_context);
    }

    // 6. 第二遍：按精确条数分配并生成拥有型token
    TokenSequence output;
    output.reserve(static_cast<std::size_t>(count));
    static_cast<void>(visit_words(input, [&](std::string_view word) {
        output.emplace_back(word);
        return true;
    }));

    return base::Result<TokenSequence>::success(std::move(output));
}
} // namespace finch::text
