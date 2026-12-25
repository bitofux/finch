/*
 * PROJECT : FINCH
 * FILE    : document_store.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 文档库偏移表
 */

#ifndef DOCUMENT_STORE_HPP
#define DOCUMENT_STORE_HPP

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/result.hpp>
#include <finch/document/record_format.hpp>

namespace finch::document {

/**
 * 偏移表格式版本。
 */
inline constexpr std::uint16_t offset_table_version = 1;

/**
 * 文档库与偏移表的预算，五项均须为正数。
 */
struct DocumentStoreLimits final {
    RecordFormatLimits record;           // 复用单字段与单记录预算
    std::uint64_t max_documents = 0;     // 最大文档条数
    std::uint64_t max_library_bytes = 0; // 完整记录库字节上限
    std::uint64_t max_table_bytes = 0;   // 完整偏移表字节上限，含32字节头和每项24字节
};

/**
 * 偏移表中的一项：文档身份对应的记录库字节区间。
 */
struct OffsetEntry final {
    finch::base::DocumentId doc_id; // 文档身份
    std::uint64_t offset = 0;       // 记录在库中的起始字节偏移
    std::uint64_t length = 0;       // 完整记录字节数，至少64
};

/**
 * 可修改的偏移表；有效表按 DocumentId 严格升序。
 */
struct OffsetTable final {
    std::vector<OffsetEntry> entries; // 按 DocumentId 严格递增的表项
    std::uint64_t library_bytes = 0;  // 完整记录库字节数
};

/**
 * 验证预算、表尺寸、身份顺序与记录库的完整覆盖，不访问文件。
 */
[[nodiscard]] base::Result<void> validate_offset_table(
    const OffsetTable &table, const DocumentStoreLimits &limits);

/**
 * 按偏移表格式版本1编码有效表。
 */
[[nodiscard]] base::Result<std::string> encode_offset_table(
    const OffsetTable &table, const DocumentStoreLimits &limits);

/**
 * 验证并解码恰好一个完整偏移表。
 */
[[nodiscard]] base::Result<OffsetTable> decode_offset_table(
    std::string_view bytes, const DocumentStoreLimits &limits);

} // namespace finch::document

#endif // DOCUMENT_STORE_HPP
