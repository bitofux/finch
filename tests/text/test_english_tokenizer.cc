/*
 * PROJECT : FINCH
 * FILE    : test_english_tokenizer.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : 测试英文分词器 
 */

#include "support/check.hpp"

#include <memory>
#include <string>

#include <finch/text/english_tokenizer.hpp>

using finch::text::EnglishTokenizer;
using finch::text::TokenizationLimits;
using finch::text::Tokenizer;
using finch::text::TokenSequence;

namespace {
const TokenizationLimits generous{65536, 65536, 65536, 65536};

// 断言切词成功且结果等于words
bool expect(
    std::string_view input, const TokenSequence &words, TokenizationLimits limits = generous) {
    auto result = EnglishTokenizer{}.tokenize(input, limits);
    return result && result.value() == words;
}

// 断言切词失败且context等于给定值
bool fails(std::string_view input, TokenizationLimits limits, std::string_view context) {
    auto result = EnglishTokenizer{}.tokenize(input, limits);
    return !result && result.error().context == context;
}
} // namespace

int main() {
    // 1. 空输入和只有分隔符
    CHECK(expect("", {}));
    CHECK(expect(" ,;!\t\n_中文é\ufeff", {}));

    // 2. 大小写保留，重复词逐个保留
    CHECK(expect("One ONE one 123 a1 B2 123", {"One", "ONE", "one", "123", "a1", "B2", "123"}));

    // 3. 标点只做分隔，不连接
    CHECK(expect("don't e-mail foo_bar C++ 3.14 a/b",
        {"don", "t", "e", "mail", "foo", "bar", "C", "3", "14", "a", "b"}));

    // 4. 非ASCII字符都是分隔符，不音译不折叠
    CHECK(expect("café résumé 中文A𠀀B😀C", {"caf", "r", "sum", "A", "B", "C"}));

    // 5. 末尾词段不依赖结尾分隔符；前后重复分隔符不产生空词
    CHECK(expect("word", {"word"}));
    CHECK(expect("---word---", {"word"}));

    // 6. 非法UTF-8和NUL
    CHECK(fails("\xff", generous, "tokenizer.utf8"));
    CHECK(fails("\xe2\x82", generous, "tokenizer.utf8"));
    {
        auto result = EnglishTokenizer{}.tokenize("中AB\xff", generous);
        CHECK(!result && result.error().message.find("byte 5") != std::string::npos);
    }
    CHECK(fails(std::string("AB\0CD", 5), generous, "tokenizer.nul"));

    // 7. 预算：为零；四项精确等于上限合法，少一则对应失败
    CHECK(fails("", {0, 1, 1, 1}, "tokenizer.limits"));
    CHECK(fails("", {1, 0, 1, 1}, "tokenizer.limits"));
    CHECK(fails("", {1, 1, 0, 1}, "tokenizer.limits"));
    CHECK(fails("", {1, 1, 1, 0}, "tokenizer.limits"));
    CHECK(expect("Ab 12", {"Ab", "12"}, {5, 2, 2, 4}));
    CHECK(fails("Ab 12", {4, 2, 2, 4}, "tokenizer.input_bytes"));
    CHECK(fails("Ab 12", {5, 1, 2, 4}, "tokenizer.tokens"));
    CHECK(fails("Ab 12", {5, 2, 1, 4}, "tokenizer.token_bytes"));
    CHECK(fails("Ab 12", {5, 2, 2, 3}, "tokenizer.output_bytes"));

    // 8. 输入预算按字节计，非ASCII分隔符不占token预算
    CHECK(expect("中文", {}, {6, 1, 1, 1}));
    CHECK(fails("中文", {5, 1, 1, 1}, "tokenizer.input_bytes"));

    // 9. 结果拥有存储，输入被覆盖后仍然有效
    {
        TokenSequence words;
        {
            std::string input = "A1, B2 A1";
            auto result = EnglishTokenizer{}.tokenize(input, generous);
            CHECK(result);
            words = std::move(result).value();
            input.assign(input.size(), 'x');
        }
        CHECK(words == TokenSequence({"A1", "B2", "A1"}));
    }

    // 10. 通过基类指针多态调用，销毁时调用派生类析构函数
    {
        struct OtherTokenizer final : Tokenizer {
            bool &destroyed;

            explicit OtherTokenizer(bool &flag) : destroyed(flag) {}

            ~OtherTokenizer() noexcept override {
                destroyed = true;
            }

            finch::base::Result<TokenSequence> tokenize(
                std::string_view, const TokenizationLimits &) const override {
                return finch::base::Result<TokenSequence>::success({"other"});
            }
        };

        bool destroyed = false;
        {
            std::unique_ptr<Tokenizer> polymorphic = std::make_unique<OtherTokenizer>(destroyed);
            CHECK(polymorphic->tokenize("", generous).value() == TokenSequence({"other"}));
        }
        CHECK(destroyed);

        // 英文分词器本身也能通过基类引用使用
        const EnglishTokenizer concrete;
        const Tokenizer &base = concrete;
        CHECK(base.tokenize("Ab 42", generous).value() == TokenSequence({"Ab", "42"}));
    }

    std::cout << "ok\n";
    return 0;
}
