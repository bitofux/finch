/*
 * PROJECT : FINCH
 * FILE    : record_format.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 文档记录与二进制格式
 */

#ifndef RECORD_FORMAT_HPP
#define RECORD_FORMAT_HPP

#include <cstdint>
#include <string>
#include <string_view>

#include <finch/base/document_id.hpp>
#include <finch/base/result.hpp>
#include <finch/document/document.hpp>

namespace finch::document {

/**
 * 磁盘记录格式版本，与DocumentId和快照格式独立。
 */
inline constexpr std::uint16_t record_format_version = 1;

/**
 * 记录固定头的字节数；所有长度和偏移均以字节计。
 */
inline constexpr std::uint16_t record_header_bytes = 32;

/**
 * 记录编码的两个正预算。
 */
struct RecordFormatLimits final {
    std::uint64_t max_field_bytes = 0;  // 每个字符串字段的字节数上限
    std::uint64_t max_record_bytes = 0; // 单条完整记录（含头）的字节数上限
};

/**
 * 校验或编码一条记录后得到的身份与尺寸。
 */
struct RecordFormatInfo final {
    finch::base::DocumentId doc_id; // 文档身份
    std::uint64_t byte_size = 0;    // 完整记录字节数，包含头
};

/**
 * 按记录格式版本1编码一篇Document。
 */
[[nodiscard]] base::Result<std::string> encode_record(
    const Document &document, const RecordFormatLimits &limits);

/**
 * 校验恰好一条完整记录的结构、长度与CRC-32。
 */
[[nodiscard]] base::Result<RecordFormatInfo> validate_record(
    std::string_view bytes, const RecordFormatLimits &limits);

/**
 * 校验并解码一条完整记录为Document。
 */
[[nodiscard]] base::Result<Document> decode_record(
    std::string_view bytes, const RecordFormatLimits &limits);

} // namespace finch::document

#endif // RECORD_FORMAT_HPP
