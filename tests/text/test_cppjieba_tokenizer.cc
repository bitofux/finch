/*
 * PROJECT : FINCH
 * FILE    : test_cppjieba_tokenizer.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : 
 */
#include "support/check.hpp"
#include "support/cppjieba_fixture.hpp"

#include <string>
#include <utility>
#include <vector>

#include <finch/text/cppjieba_tokenizer.hpp>

using finch::test::CppJiebaFixture;
using finch::text::CppJiebaConfig;
using finch::text::CppJiebaTokenizer;
using finch::text::TokenizationLimits;
using finch::text::TokenSequence;

namespace {
const TokenizationLimits generous{10000, 1000, 1000, 10000};

// 断言分词成功且结果等于expected
bool words(const CppJiebaTokenizer &tokenizer,
    std::string_view input,
    const TokenSequence &expected,
    TokenizationLimits limits = generous) {
    auto result = tokenizer.tokenize(input, limits);
    return result && result.value() == expected;
}

// 断言构造失败且context等于给定值
bool invalid(CppJiebaConfig config, std::string_view context) {
    auto result = CppJiebaTokenizer::create(std::move(config));
    return !result && result.error().context == context;
}
} // namespace

int main() {
    CppJiebaFixture files;
    auto make = CppJiebaTokenizer::create(files.config());
    CHECK(make);
    const CppJiebaTokenizer &tokenizer = *make.value();

    // 1. 基本切词规则
    CHECK(words(tokenizer, "", {}));
    CHECK(words(tokenizer, "，😀é\t\n", {}));
    CHECK(words(tokenizer, "中文A1 中国,中文", {"中文", "A1", "中国", "中文"}));
    CHECK(words(tokenizer, "a_B-C.d'e 12.5", {"a", "B", "C", "d", "e", "12", "5"}));
    CHECK(words(tokenizer, "中文\xEF\xBB\xBF中国", {"中文", "中国"})); // BOM是分隔符
    CHECK(words(tokenizer, "〇𠀀", {"〇", "𠀀"}));                     // U+3007和扩展B汉字
    CHECK(words(tokenizer, "曙光", {"曙", "光"}));                     // 关闭HMM

    // 2. HMM开关改变未知词边界
    {
        auto hmm = CppJiebaTokenizer::create(files.config(true));
        CHECK(hmm);
        CHECK(words(*hmm.value(), "曙光", {"曙光"}));
    }

    // 3. 用户词典改变边界
    {
        auto config = files.config();
        config.user_dictionary_path = (files.root / "user").string();
        auto user = CppJiebaTokenizer::create(config);
        CHECK(user);
        CHECK(words(*user.value(), "中国北京", {"中国北京"}));
    }

    // 4. 预算：等于上限合法，少一报对应context，为零报limits
    {
        const std::string input = "中文 A1中文";
        const TokenizationLimits exact{input.size(), 3, 6, 14};
        auto result = tokenizer.tokenize(input, exact);
        CHECK(result && result.value() == TokenSequence({"中文", "A1", "中文"}));

        auto l = exact;
        --l.max_input_bytes;
        CHECK(!tokenizer.tokenize(input, l));
        CHECK(tokenizer.tokenize(input, l).error().context == "tokenizer.input_bytes");
        l = exact;
        --l.max_tokens;
        CHECK(tokenizer.tokenize(input, l).error().context == "tokenizer.tokens");
        l = exact;
        --l.max_token_bytes;
        CHECK(tokenizer.tokenize(input, l).error().context == "tokenizer.token_bytes");
        l = exact;
        --l.max_output_bytes;
        CHECK(tokenizer.tokenize(input, l).error().context == "tokenizer.output_bytes");

        auto z = exact;
        z.max_input_bytes = 0;
        CHECK(tokenizer.tokenize("", z).error().context == "tokenizer.limits");
    }

    // 5. 编码错误优先于输出预算
    {
        auto bad = tokenizer.tokenize(std::string("A B\xff", 4), {10, 1, 1, 1});
        CHECK(!bad && bad.error().context == "tokenizer.utf8");
        auto nul = tokenizer.tokenize(std::string("A\0B", 3), generous);
        CHECK(!nul && nul.error().context == "tokenizer.nul");
    }

    // 6. 配置和资源校验失败
    {
        auto cfg = files.config();
        cfg.max_file_bytes = 0;
        CHECK(invalid(cfg, "cppjieba.config"));

        for (const std::string &path : std::vector<std::string>{
                 "", "dict", "/tmp/../dict", "/tmp//dict", "/tmp/./dict", "/tmp/"}) {
            cfg = files.config();
            cfg.dictionary_path = path;
            CHECK(invalid(cfg, "cppjieba.config"));
        }

        cfg = files.config();
        cfg.user_dictionary_path = "";
        CHECK(invalid(cfg, "cppjieba.config"));

        cfg = files.config();
        cfg.dictionary_path = (files.root / "missing").string();
        CHECK(invalid(cfg, "cppjieba.io"));

        cfg = files.config();
        cfg.dictionary_path = files.root.string();
        CHECK(invalid(cfg, "cppjieba.io"));

        // 符号链接被拒
        std::filesystem::create_symlink(files.root / "dict", files.root / "link");
        cfg = files.config();
        cfg.dictionary_path = (files.root / "link").string();
        CHECK(invalid(cfg, "cppjieba.io"));
    }

    // 7. 文件字节预算：等于上限合法，少一失败
    {
        auto cfg = files.config();
        cfg.max_file_bytes = finch::test::cppjieba_model.size();
        CHECK(CppJiebaTokenizer::create(cfg));
        --cfg.max_file_bytes;
        CHECK(invalid(cfg, "cppjieba.file_bytes"));
    }

    // 8. 词典格式错误
    {
        for (const std::string &broken : std::vector<std::string>{"",
                 "中文 0 n\n",
                 "中文 -1 n\n",
                 "中文 2147483648 n\n",
                 "中文 1.5 n\n",
                 "中文 1\n",
                 "中文 1 n extra\n",
                 "中文 1 n\n中文 2 n\n",
                 "中\t文 1 n\n",
                 "中文 1 n\n\n"}) {
            files.write("dict", broken);
            CHECK(invalid(files.config(), "cppjieba.dictionary"));
        }
        files.write("dict", std::string(513, 'x') + " 1 n\n");
        CHECK(invalid(files.config(), "cppjieba.dictionary"));
        files.write("dict", std::string("\xff 1 n", 5));
        CHECK(invalid(files.config(), "cppjieba.utf8"));
        files.write("dict", std::string("中\0 1 n", 8));
        CHECK(invalid(files.config(), "cppjieba.nul"));
        files.write("dict", finch::test::cppjieba_dictionary);
    }

    // 9. HMM模型格式错误
    {
        for (const std::string &broken :
            std::vector<std::string>{"bad", "0 0 0 0\n", finch::test::cppjieba_model + "0\n"}) {
            files.write("hmm", broken);
            CHECK(invalid(files.config(), "cppjieba.hmm_model"));
        }
        for (const std::string &replacement :
            std::vector<std::string>{"nan", "inf", "1", "-3.15e100", "bad"}) {
            auto m = finch::test::cppjieba_model;
            m.replace(m.find("0 -100"), 1, replacement);
            files.write("hmm", m);
            CHECK(invalid(files.config(), "cppjieba.hmm_model"));
        }
        for (const std::string &replacement : std::vector<std::string>{
                 "曙:0,曙:0", "曙光:0", "曙:0,", ",曙:0", "曙:0,,光:0", "曙::0"}) {
            auto m = finch::test::cppjieba_model;
            m.replace(m.find("曙:0,光:0"), std::string("曙:0,光:0").size(), replacement);
            files.write("hmm", m);
            CHECK(invalid(files.config(), "cppjieba.hmm_model"));
        }
        files.write("hmm", finch::test::cppjieba_model);
    }

    // 10. 用户词典格式：空文件合法，错误行被拒
    {
        auto config = files.config();
        config.user_dictionary_path = (files.root / "user").string();
        for (const std::string &broken :
            std::vector<std::string>{"中文 0 n\n", "中文 1 n extra\n", "中文\n中文\n"}) {
            files.write("user", broken);
            CHECK(invalid(config, "cppjieba.user_dictionary"));
        }
        for (const std::string &valid :
            std::vector<std::string>{"", "中国北京\n", "中国北京 nz\n", "中国北京 1000 nz\r\n"}) {
            files.write("user", valid);
            CHECK(CppJiebaTokenizer::create(config));
        }
    }

    // 11. 同一路径的新实例读取新资源，无全局缓存
    {
        files.write("dict", finch::test::cppjieba_dictionary + "中国北京 1000 nz\n");
        auto fresh = CppJiebaTokenizer::create(files.config());
        CHECK(fresh);
        CHECK(words(*fresh.value(), "中国北京", {"中国北京"}));
        files.write("dict", finch::test::cppjieba_dictionary);
    }

    // 12. 输出独立拥有，输入被覆盖、分词器销毁后仍有效
    {
        std::string owned_input = "中文";
        auto owned = tokenizer.tokenize(owned_input, generous);
        owned_input = "changed";
        make.value().reset();
        CHECK(owned && owned.value() == TokenSequence({"中文"}));
    }

    std::cout << "ok\n";
    return 0;
}
