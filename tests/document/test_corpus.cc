#include "../support/check.hpp"

#include <cstddef>
#include <finch/document/corpus.hpp>
#include <string>

int main() {
    // 1. 扫描小测试集
    {
        using finch::document::scan_corpus;
        auto r = scan_corpus("tests/data");
        CHECK(r.documents.size() == 7);
        CHECK(r.errors.empty());

        // DocId从0开始连续
        for (std::size_t i = 0; i < r.documents.size(); ++i) {
            CHECK(r.documents[i].id_.value() == i);
        }

        // 来源名是相对路径，使用'/'分隔，不含根目录本身
        // 排序后第一个应该是字节序最小的路径
        bool found_rfc40 = false;
        bool found_html = false;

        for (const auto &doc : r.documents) {
            if (doc.source_.find("rfc40") != std::string::npos) {
                found_rfc40 = true;
                CHECK(doc.source_.find("tests/data") == std::string::npos);
            }

            if (doc.source_.find("en/html/about.html") != std::string::npos) {
                found_html = true;
                CHECK(!doc.title_.empty());
                CHECK(!doc.content_.empty());
                CHECK(doc.content_.find("About this documentation") != std::string::npos);
                CHECK(doc.url_.has_value());
                CHECK(*doc.url_ == "https://docs.python.org/3/about.html");
            }
        }

        CHECK(found_rfc40);
        CHECK(found_html);
    }

    // 2. 不存在的目录直接返回错误，不崩溃
    {
        using finch::document::scan_corpus;

        auto r = scan_corpus("tests/data/not_exist");
        CHECK(r.documents.empty());
        CHECK(!r.errors.empty());
    }

    std::cout << "ok\n";
    return 0;
}
