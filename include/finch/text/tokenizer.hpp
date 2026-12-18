/*
 * PROJECT : FINCH
 * FILE    : tokenizer.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : 分词器抽象接口
 */

#ifndef TOKENIZER_HPP
#define TOKENIZER_HPP

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <finch/base/result.hpp>

namespace finch::text {

/**
 * 拥有每个token的有序序列，不依赖输入文本的生命周期。
 */
using TokenSequence = std::vector<std::string>;

/**
 * 分词的四项字节和数量预算，均须为正数，等于上限合法。
 */
struct TokenizationLimits final {
    std::uint64_t max_input_bytes = 0;  // 输入UTF-8字节上限，在校验和输出分配之前检查
    std::uint64_t max_tokens = 0;       // 输出token条数上限，重复词逐个计数
    std::uint64_t max_token_bytes = 0;  // 任一token的UTF-8字节数上限，不是字符数
    std::uint64_t max_output_bytes = 0; // 全部token字节之和上限，不含分隔符和容器开销
};

/**
 * 分词器的统一接口；具体词边界由各实现决定。
 * 返回的token拥有自己的存储，不依赖输入或分词器存活。
 */
class Tokenizer {
public:
    virtual ~Tokenizer() noexcept = default;

    /**
     * 校验输入并生成拥有型token序列，失败时不返回部分结果。
     */
    [[nodiscard]] virtual base::Result<TokenSequence> tokenize(
        std::string_view input, const TokenizationLimits &limits) const = 0;
};

} // namespace finch::text

#endif // TOKENIZER_HPP
