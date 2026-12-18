/*
 * PROJECT : FINCH
 * FILE    : test_normalize.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <string>

#include <finch/text/normalize.hpp>

using finch::text::normalize_utf8;
using finch::text::NormalizationLimits;

namespace {
const NormalizationLimits generous{1 << 20, 1 << 20};

// 断言规范化成功且结果等于wanted
bool expect(
    std::string_view input, std::string_view wanted, NormalizationLimits limits = generous) {
    auto result = normalize_utf8(input, limits);
    return result && result.value() == wanted;
}

// 断言规范化失败且context等于给定值
bool fails(std::string_view input, NormalizationLimits limits, std::string_view context) {
    auto result = normalize_utf8(input, limits);
    return !result && result.error().context == context;
}
} // namespace

int main() {
    // 1. 空白折叠、首尾去除、ASCII小写
    CHECK(expect("", ""));
    CHECK(expect(" \t\r\n\v\f", ""));
    CHECK(expect("\r\nHELLO\t WORLD\rTail\n", "hello world tail"));
    CHECK(expect("  A　B\u00a0C  ", "a b c")); // 全角空格和不间断空格也是空白

    // 2. 标点、数字、中文原样保留
    CHECK(expect("  中文 ABC 2026.10 C++ foo_bar isn't!  ", "中文 abc 2026.10 c++ foo_bar isn't!"));

    // 3. 非ASCII大小写不折叠，零宽字符不是空白
    CHECK(expect("É Σ İ Straße", "É Σ İ straße"));
    CHECK(expect("A\u200bB\ufeffC", "a\u200bb\ufeffc"));

    // 4. 非法UTF-8和NUL，报告字节偏移
    CHECK(fails("\xff", generous, "normalize.utf8"));
    CHECK(fails("\xed\xa0\x80", generous, "normalize.utf8"));
    CHECK(fails("\xe2\x82", generous, "normalize.utf8"));
    {
        auto result = normalize_utf8("ABC\xff", generous);
        CHECK(!result && result.error().message.find("byte 3") != std::string::npos);
    }
    CHECK(fails(std::string("AB\0CD", 5), generous, "normalize.nul"));

    // 5. 预算：为零、输入超限、输出超限；等于上限合法
    CHECK(fails("", {0, 1}, "normalize.limits"));
    CHECK(fails("", {1, 0}, "normalize.limits"));
    CHECK(expect("A", "a", {1, 1}));
    CHECK(fails("中", {2, 3}, "normalize.input_bytes"));
    CHECK(fails("中", {3, 2}, "normalize.output_bytes"));
    CHECK(expect("A B", "a b", {3, 3}));
    CHECK(fails("A B", {3, 2}, "normalize.output_bytes"));
    // 被丢弃的尾部空白不占输出预算
    CHECK(expect("A　　　　", "a", {13, 1}));

    // 6. 幂等：规范化结果再规范化不变
    {
        auto once = normalize_utf8("  Hello　WORLD  ", generous);
        CHECK(once);
        auto twice = normalize_utf8(once.value(), generous);
        CHECK(twice && twice.value() == once.value());
    }

    std::cout << "ok\n";
    return 0;
}
