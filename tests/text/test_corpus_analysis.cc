/*
 * PROJECT : FINCH
 * FILE    : test_corpus_analysis.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-18
 * BRIEF   : A3.9真实Document验证
 */

#include "support/check.hpp"

#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>

#include <finch/document/corpus.hpp>
#include <finch/text/english_tokenizer.hpp>
#include <finch/text/text_pipeline.hpp>

using finch::document::scan_corpus;
using finch::text::EnglishTokenizer;
using finch::text::StopWords;
using finch::text::TextPipeline;
using finch::text::TextPipelineLimits;

namespace {
// 每篇文档使用的管线预算
const TextPipelineLimits document_limits{{1 << 20, 1 << 20},
    {1 << 20, 1 << 20, 1 << 16, 1 << 20},
    {1 << 20, 1 << 20, 1 << 16, 1 << 20, 1 << 20, 1 << 20, 1 << 20}};

// 读取整个文件，失败返回空字符串
std::string slurp(const char *path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// 检查词频表自洽：每项次数为正，且总和等于 total_tokens，总和等于序列条数
bool consistent(const finch::text::TokenAnalysis &analysis) {
    if (analysis.tokens.size() != analysis.tf.total_tokens) {
        return false;
    }

    std::uint64_t sum = 0;
    for (const auto &entry : analysis.tf.terms) {
        if (entry.second == 0) {
            return false;
        }
        sum += entry.second;
    }
    return sum == analysis.tf.total_tokens;
}
} // namespace

int main() {
    // 1. 加载真实停用词资源
    const std::string english_stops = slurp("resources/stop_words_eng.txt");
    const std::string chinese_stops = slurp("resources/stop_words_zh.txt");
    CHECK(!english_stops.empty() && !chinese_stops.empty());

    auto stops = StopWords::parse({english_stops, chinese_stops}, {1 << 20, 4096, 64, 1 << 20});
    CHECK(stops);

    // 2. 创建英文管线
    auto created =
        TextPipeline::create(std::make_unique<EnglishTokenizer>(), std::move(stops).value());
    CHECK(created);
    auto pipeline = std::move(created).value();

    // 3. 扫描小测试集，对每篇文档的标题和正文分别分析
    auto corpus = scan_corpus("tests/data");
    CHECK(corpus.errors.empty());
    CHECK(corpus.documents.size() == 7);

    for (const auto &document : corpus.documents) {
        auto body = pipeline->analyze(document.content_, document_limits);
        CHECK(body);
        CHECK(consistent(body.value()));

        auto title = pipeline->analyze(document.title_, document_limits);
        CHECK(title);
        CHECK(consistent(title.value()));
    }

    // 4. 具体结果：英文 HTML 的正文应包含 "asyncio" 之类的真实词，"the"/"of" 等停用词应被过滤
    for (const auto &document : corpus.documents) {
        if (document.source_.find("en/html/about.html") != std::string::npos) {
            auto body = pipeline->analyze(document.content_, document_limits);
            CHECK(body);
            CHECK(body.value().tf.terms.find("documentation") != body.value().tf.terms.end());
            CHECK(body.value().tf.terms.find("the") == body.value().tf.terms.end());
            CHECK(body.value().tf.terms.find("of") == body.value().tf.terms.end());
            CHECK(body.value().tf.total_tokens > 0);
        }
    }

    // 5. 英文 TXT 同样可分析
    for (const auto &document : corpus.documents) {
        if (document.source_.find("rfc40.txt") != std::string::npos) {
            auto body = pipeline->analyze(document.content_, document_limits);
            CHECK(body);
            CHECK(body.value().tf.total_tokens > 0);
            CHECK(body.value().tf.terms.find("protocol") != body.value().tf.terms.end());
        }
    }

    std::cout << "ok\n";
    return 0;
}
