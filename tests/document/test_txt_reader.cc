#include "../support/check.hpp"

#include <finch/document/txt_reader.hpp>

using finch::base::DocumentId;
using finch::document::TxtDocumentInput;
using finch::document::read_txt;

int main() {
    // 1. CRLF 和单独 CR 都变成 LF
    {
        auto out = read_txt({DocumentId{0}, "a.txt", "one\r\ntwo\rthree\n", std::nullopt});
        CHECK(out.document.has_value());
        CHECK(out.document->content_ == "one\ntwo\nthree\n");
    }
    // 2. 标题回退:取文件名去掉扩展名
    {
        auto out = read_txt({DocumentId{1}, "rfc/rfc40.txt", "body", std::nullopt});
        CHECK(out.title_from_filename);
        CHECK(out.document->title_ == "rfc40");
    }
    // 3. 点开头的文件名不去扩展名;调用方给标题就不回退;全空白标题视同没给
    {
        auto out = read_txt({DocumentId{2}, "d/.hidden", "b", std::nullopt});
        CHECK(out.document->title_ == ".hidden");

        out = read_txt({DocumentId{3}, "x/y.txt", "b", std::optional<std::string>{"我的标题"}});
        CHECK(!out.title_from_filename);
        CHECK(out.document->title_ == "我的标题");

        out = read_txt({DocumentId{4}, "x/y.txt", "b", std::optional<std::string>{"   "}});
        CHECK(out.title_from_filename);
    }
    // 4. BOM 原样保留在正文开头
    {
        auto out = read_txt({DocumentId{5}, "z.txt", "\xef\xbb\xbfhello", std::nullopt});
        CHECK(out.document->content_.substr(0, 3) == "\xef\xbb\xbf");
    }
    // 5. 空正文合法;含 NUL 拒绝
    {
        auto out = read_txt({DocumentId{6}, "z.txt", "", std::nullopt});
        CHECK(out.document.has_value());
        CHECK(out.document->content_.empty());

        out = read_txt({DocumentId{7}, "z.txt", std::string("a\0b", 3), std::nullopt});
        CHECK(!out.document.has_value());
    }

    std::cout << "ok\n";
    return 0;
}
