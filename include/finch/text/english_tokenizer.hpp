/*
 * PROJECT : FINCH
 * FILE    : english_tokenizer.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : 英文分词器
 */

#ifndef ENGLISH_TOKENIZER_HPP
#define ENGLISH_TOKENIZER_HPP

#include <string_view>

#include <finch/text/tokenizer.hpp>

namespace finch::text {
/*
 * 按最大连续ASCII字母和数字切词的无状态分词器
 * 其余字符，包括全部非ASCII字符都是分隔符；不改变大小写，不去重
 */
class EnglishTokenizer final : public Tokenizer {
public:
    /*
     * 按固定规则切词，沿用Tokenizer的校验、预算和拥有型结果约定
     */
    [[nodiscard]] base::Result<TokenSequence> tokenize(
        std::string_view input, const TokenizationLimits &limits) const override;
};
} // namespace finch::text

#endif // ENGLISH_TOKENIZER_HPP
