/*
 * PROJECT : FINCH
 * FILE    : test_record_format.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <finch/document/record_format.hpp>

using finch::base::DocumentId;
using finch::base::Result;
using finch::document::decode_record;
using finch::document::Document;
using finch::document::encode_record;
using finch::document::RecordFormatInfo;
using finch::document::RecordFormatLimits;
using finch::document::record_header_bytes;
using finch::document::record_format_version;
using finch::document::validate_record;

namespace {
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();
const RecordFormatLimits generous{4096, 32768};

bool fails(const Result<RecordFormatInfo> &result, std::string_view context) {
    return !result && result.error().context == context;
}
} // namespace

int main() {
    // 1. 基本编码与解码：NUL 和换行原样保存，url 有线区分存在与缺失
    {
        std::string content(4096, 'x');
        content.replace(100, 4, std::string("a\0b\n", 4));
        const Document original{DocumentId{7},
            "feeds/a.xml",
            "河边纸船",
            content,
            std::string{"https://x.invalid/boat"}};

        auto encoded = encode_record(original, generous);
        CHECK(encoded);

        auto info = validate_record(encoded.value(), generous);
        CHECK(info);
        CHECK(info.value().doc_id == DocumentId{7});
        CHECK(info.value().byte_size == encoded.value().size());

        auto decoded = decode_record(encoded.value(), generous);
        CHECK(decoded);
        CHECK(decoded.value().id_ == DocumentId{7});
        CHECK(decoded.value().source_ == "feeds/a.xml");
        CHECK(decoded.value().title_ == "河边纸船");
        CHECK(decoded.value().content_ == content);
        CHECK(decoded.value().url_ && *decoded.value().url_ == "https://x.invalid/boat");
    }

    // 2. url 存在但为空 vs 不存在；空标题/正文/来源；边界 DocId
    {
        const Document with_url{DocumentId{0}, "a.txt", "", "", std::string{}};
        auto a = encode_record(with_url, generous);
        CHECK(a);
        auto da = decode_record(a.value(), generous);
        CHECK(da && da.value().url_.has_value() && da.value().url_->empty());

        const Document without_url{DocumentId{maximum}, "a.txt", "t", "c", std::nullopt};
        auto b = encode_record(without_url, generous);
        CHECK(b);
        auto db = decode_record(b.value(), generous);
        CHECK(db && !db.value().url_.has_value());
        CHECK(db.value().id_ == DocumentId{maximum});
        CHECK(db.value().title_ == "t" && db.value().content_ == "c");
    }

    // 3. 固定头字段
    {
        const Document doc{DocumentId{42}, "s.txt", "t", "c", std::nullopt};
        auto encoded = encode_record(doc, generous);
        CHECK(encoded);
        CHECK(record_format_version == 1);
        CHECK(record_header_bytes == 32);
        CHECK(std::string_view{encoded.value()}.substr(0, 4) == "FNDR");
    }

    // 4. 预算与损坏检查
    {
        const Document doc{DocumentId{1}, "s.txt", "title", "content", std::string{"u"}};
        auto encoded = encode_record(doc, generous).value();

        // budget 为 0
        CHECK(fails(validate_record(encoded, {0, 1}), "record.limits"));
        CHECK(fails(validate_record(encoded, {1, 0}), "record.limits"));
        auto bad_encode = encode_record(doc, {0, 1});
        CHECK(!bad_encode && bad_encode.error().context == "record.limits");

        // 字段超预算 / 记录超预算
        CHECK(!encode_record(doc, {2, 32768}));
        CHECK(!encode_record(doc, {4096, 32}));

        // 截断
        for (std::size_t size = 0; size < encoded.size(); ++size) {
            auto r = validate_record(std::string_view{encoded}.substr(0, size), generous);
            CHECK(!r);
        }

        // 单比特翻转
        for (std::size_t pos = 0; pos < encoded.size(); ++pos) {
            auto broken = encoded;
            broken[pos] = static_cast<char>(broken[pos] ^ 1);
            auto r = validate_record(broken, generous);
            CHECK(!r);
        }

        // 尾随字节
        auto trailing = encoded + "x";
        auto r = validate_record(trailing, generous);
        CHECK(!r && r.error().context == "record.length");
    }

    std::cout << "ok\n";
    return 0;
}
