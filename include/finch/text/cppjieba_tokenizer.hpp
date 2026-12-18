/*
 * PROJECT : FINCH
 * FILE    : cppjieba_tokenizer.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 中文分词器
 */

#ifndef CPPJIEBA_TOKENIZER_HPP
#define CPPJIEBA_TOKENIZER_HPP

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <finch/text/tokenizer.hpp>

namespace finch::text {

/**
 * 初始化时显式提供并拥有的CppJieba资源配置。
 */
struct CppJiebaConfig final {
    std::string dictionary_path; // 主词典绝对路径；每行"word freq tag"，严格UTF-8且不得为空
    std::string hmm_model_path;  // HMM模型绝对路径；无论use_hmm与否都会完整校验和装载
    std::optional<std::string> user_dictionary_path; // 用户词典绝对路径；nullopt不加载，空文件合法
    std::uint64_t max_file_bytes = 0;                // 每个资源文件独立的字节上限，须为正数
    bool use_hmm = true; // 汉字段是否启用HMM混合切分；false只走词典DAG路径
};

/**
 * 只读的中文分词适配器：ASCII字母数字段直接成一个词，连续汉字段交给CppJieba。
 * 初始化完成后不再读取文件，公共接口不暴露CppJieba的头文件或对象。
 */
class CppJiebaTokenizer final : public Tokenizer {
public:
    /**
     * 读取并严格校验主词典、HMM模型和可选用户词典，成功后一次性发布分词器。
     */
    [[nodiscard]] static base::Result<std::unique_ptr<CppJiebaTokenizer>> create(
        CppJiebaConfig config);

    ~CppJiebaTokenizer() noexcept override;
    CppJiebaTokenizer(const CppJiebaTokenizer &) = delete;
    CppJiebaTokenizer &operator=(const CppJiebaTokenizer &) = delete;
    CppJiebaTokenizer(CppJiebaTokenizer &&) = delete;
    CppJiebaTokenizer &operator=(CppJiebaTokenizer &&) = delete;

    /**
     * 按Tokenizer的预算和拥有型结果约定分词，运行期间不访问资源文件。
     */
    [[nodiscard]] base::Result<TokenSequence> tokenize(
        std::string_view input, const TokenizationLimits &limits) const override;

private:
    struct Impl;
    explicit CppJiebaTokenizer(std::unique_ptr<Impl> implementation) noexcept;

    std::unique_ptr<Impl> implementation_; // 拥有词典、模型和MixSegment，完整定义在实现文件
};

} // namespace finch::text

#endif // CPPJIEBA_TOKENIZER_HPP
