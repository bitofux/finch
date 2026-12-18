/*
 * PROJECT : FINCH
 * FILE    : test_stop_words.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <fstream>
#include <iterator>
#include <string>

#include <finch/text/stop_words.hpp>

using finch::text::StopWordLimits;
using finch::text::StopWords;

namespace {
const StopWordLimits generous{10000, 1000, 1000, 10000};

// 断言解析失败且context等于给定值
bool fails(
    const std::vector<std::string_view> &sources, StopWordLimits limits, std::string_view context) {
    auto result = StopWords::parse(sources, limits);
    return !result && result.error().context == context;
}

// 读取整个文件，失败返回空字符串
std::string slurp(const char *path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
} // namespace

int main() {
    // 1. 规范化、重复项、BOM、CRLF、字面标点同时生效
    {
        auto stops =
            StopWords::parse({"\xef\xbb\xbf THE\r\n的\nTHE\n \t\n#\na's\n", " the\n"}, generous);
        CHECK(stops);
        const std::set<std::string, std::less<>> wanted{"#", "a's", "the", "的"};
        CHECK(stops.value().entries() == wanted);

        // 精确匹配：不对待查词规范化
        CHECK(stops.value().contains("the"));
        CHECK(!stops.value().contains("THE"));
        CHECK(!stops.value().contains("a"));
    }

    // 2. 空来源、全空白来源都合法，得到空集合
    {
        auto none = StopWords::parse({}, generous);
        CHECK(none && none.value().entries().empty());

        auto blank = StopWords::parse({" \t\r\n　\n"}, generous);
        CHECK(blank && blank.value().entries().empty());
    }

    // 3. 来源内部的BOM字符是词条的一部分，不会被去掉
    {
        auto mid = StopWords::parse({"x\xef\xbb\xbf\n"}, generous);
        CHECK(mid && mid.value().contains("x\xef\xbb\xbf"));
    }

    // 4. 一行多个词、全角空格分隔都拒绝
    CHECK(fails({"a b\n"}, generous, "stopwords.entry"));
    CHECK(fails({"a　b\n"}, generous, "stopwords.entry"));

    // 5. 编码错误
    CHECK(fails({std::string("a\0b", 3)}, generous, "stopwords.nul"));
    CHECK(fails({"abc", std::string_view("\xff", 1)}, {100, 1, 1, 1}, "stopwords.utf8"));

    // 6. 预算：等于上限合法，少一失败；为零报limits
    {
        const std::string source = "a\n中国\n";
        const StopWordLimits exact{source.size(), 2, 6, 7};
        CHECK(StopWords::parse({source}, exact));

        auto l = exact;
        --l.max_input_bytes;
        CHECK(fails({source}, l, "stopwords.input_bytes"));
        l = exact;
        --l.max_entries;
        CHECK(fails({source}, l, "stopwords.entries"));
        l = exact;
        --l.max_entry_bytes;
        CHECK(fails({source}, l, "stopwords.entry_bytes"));
        l = exact;
        --l.max_vocabulary_bytes;
        CHECK(fails({source}, l, "stopwords.vocabulary_bytes"));

        CHECK(fails({}, {0, 1, 1, 1}, "stopwords.limits"));
        CHECK(fails({}, {1, 0, 1, 1}, "stopwords.limits"));
        CHECK(fails({}, {1, 1, 0, 1}, "stopwords.limits"));
        CHECK(fails({}, {1, 1, 1, 0}, "stopwords.limits"));
    }

    // 7. 集合拥有存储，来源字符串改变后仍然有效
    {
        std::string raw = " OWN \n";
        auto owned = StopWords::parse({raw}, generous);
        raw = "gone";
        CHECK(owned && owned.value().contains("own"));
    }

    // 8. 真实资源文件：CRLF、含重复词，都能解析
    {
        const std::string english = slurp("resources/stop_words_eng.txt");
        const std::string chinese = slurp("resources/stop_words_zh.txt");
        CHECK(!english.empty() && !chinese.empty());

        auto stops = StopWords::parse({english, chinese}, {1 << 20, 4096, 64, 1 << 20});
        CHECK(stops);
        CHECK(stops.value().contains("the"));
        CHECK(stops.value().contains("about"));
        CHECK(stops.value().contains("起见"));
        CHECK(!stops.value().contains("search"));
    }

    std::cout << "ok\n";
    return 0;
}
