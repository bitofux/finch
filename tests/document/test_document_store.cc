/*
 * PROJECT : FINCH
 * FILE    : test_document_store.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 
 */

#include "support/check.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <finch/document/document_store.hpp>
#include <finch/document/record_format.hpp>

using finch::base::DocumentId;
using finch::document::Document;
using finch::document::decode_offset_table;
using finch::document::DocumentStoreLimits;
using finch::document::encode_offset_table;
using finch::document::encode_record;
using finch::document::OffsetEntry;
using finch::document::OffsetTable;
using finch::document::RecordFormatLimits;
using finch::document::validate_offset_table;

namespace {
constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();
const DocumentStoreLimits limits{{4096, 32768}, 100, 1048576, 4096};

// 按给定顺序编码记录，生成对应的偏移表（表项按 DocId 排序）
OffsetTable build_table(const std::vector<Document> &documents,
    std::string &library,
    const DocumentStoreLimits &store_limits) {
    library.clear();
    OffsetTable table;
    for (const auto &doc : documents) {
        auto encoded = encode_record(doc, store_limits.record);
        CHECK(encoded);
        table.entries.push_back(
            {doc.id_, table.library_bytes, static_cast<std::uint64_t>(encoded.value().size())});
        table.library_bytes += encoded.value().size();
        library += encoded.value();
    }
    std::sort(table.entries.begin(), table.entries.end(), [](const auto &a, const auto &b) {
        return a.doc_id < b.doc_id;
    });
    return table;
}
} // namespace

int main() {
    // 1. 三条稀疏 DocId 的记录按文件顺序排列，偏移表按 DocId 排序
    const std::vector<Document> documents{
        {DocumentId{maximum}, "news/a.xml", "标题", std::string("a\0b", 3), std::string{}},
        {DocumentId{0}, "a.txt", "", "正文😀", std::nullopt},
        {DocumentId{42}, "history", "raw", "bytes\xff", std::string{"url"}}};
    std::string library;
    auto table = build_table(documents, library, limits);

    // 2. 有效表校验与编解码往返
    {
        CHECK(validate_offset_table(table, limits));
        CHECK(table.entries[0].doc_id == DocumentId{0});
        CHECK(table.entries[2].doc_id == DocumentId{maximum});
        CHECK(table.entries[2].offset == 0);

        auto encoded = encode_offset_table(table, limits);
        CHECK(encoded);
        CHECK(encoded.value().size() == 32 + 24 * 3);
        CHECK(std::string_view{encoded.value()}.substr(0, 4) == "FNDI");

        auto decoded = decode_offset_table(encoded.value(), limits);
        CHECK(decoded);
        CHECK(decoded.value().library_bytes == table.library_bytes);
        CHECK(decoded.value().entries.size() == 3);
        for (std::size_t i = 0; i < 3; ++i) {
            CHECK(decoded.value().entries[i].doc_id == table.entries[i].doc_id);
            CHECK(decoded.value().entries[i].offset == table.entries[i].offset);
            CHECK(decoded.value().entries[i].length == table.entries[i].length);
        }

        // 每一处截断、单比特翻转都被拒绝
        for (std::size_t size = 0; size < encoded.value().size(); ++size) {
            CHECK(!decode_offset_table(std::string_view{encoded.value()}.substr(0, size), limits));
        }
        for (std::size_t pos = 0; pos < encoded.value().size(); ++pos) {
            auto broken = encoded.value();
            broken[pos] = static_cast<char>(broken[pos] ^ 1);
            CHECK(!decode_offset_table(broken, limits));
        }
    }

    // 3. 预算：五项为正；精确等于上限合法
    {
        auto encoded = encode_offset_table(table, limits).value();
        CHECK(!validate_offset_table(table, {{0, 32768}, 100, 1048576, 4096}));
        CHECK(!validate_offset_table(table, {{4096, 0}, 100, 1048576, 4096}));
        CHECK(!validate_offset_table(table, {{4096, 32768}, 0, 1048576, 4096}));
        CHECK(!validate_offset_table(table, {{4096, 32768}, 100, 0, 4096}));
        CHECK(!validate_offset_table(table, {{4096, 32768}, 100, 1048576, 0}));

        const DocumentStoreLimits exact{{4096, 32768}, 3, table.library_bytes, 104};
        CHECK(encode_offset_table(table, exact));
        auto smaller = exact;
        smaller.max_table_bytes = 103;
        CHECK(!encode_offset_table(table, smaller));
        smaller = exact;
        smaller.max_documents = 2;
        CHECK(!encode_offset_table(table, smaller));
        smaller = exact;
        --smaller.max_library_bytes;
        CHECK(!validate_offset_table(table, smaller));
        (void)encoded;
    }

    // 4. 非法表：顺序、空洞、重叠、越界
    {
        auto bad = table;
        bad.entries[1].doc_id = bad.entries[0].doc_id;
        CHECK(!validate_offset_table(bad, limits));

        bad = table;
        std::swap(bad.entries[0], bad.entries[1]);
        CHECK(!validate_offset_table(bad, limits));

        bad = table;
        bad.entries[0].offset = maximum;
        CHECK(!validate_offset_table(bad, limits));

        bad = table;
        bad.entries[0].length = maximum;
        CHECK(!validate_offset_table(bad, limits));

        bad = table;
        ++bad.entries[0].offset;
        CHECK(!validate_offset_table(bad, limits));

        bad = table;
        --bad.entries[0].length;
        CHECK(!validate_offset_table(bad, limits));

        bad = table;
        ++bad.library_bytes;
        CHECK(!validate_offset_table(bad, limits));
    }

    // 5. 空表合法，编码为 32 字节头
    {
        const OffsetTable empty;
        CHECK(validate_offset_table(empty, limits));
        auto encoded = encode_offset_table(empty, limits);
        CHECK(encoded && encoded.value().size() == 32);
        auto decoded = decode_offset_table(encoded.value(), limits);
        CHECK(decoded && decoded.value().entries.empty() && decoded.value().library_bytes == 0);
    }

    std::cout << "ok\n";
    return 0;
}
