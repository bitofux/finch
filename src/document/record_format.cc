/*
 * PROJECT : FINCH
 * FILE    : record_format.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 文档记录与二进制格式 
 */

#include <finch/document/record_format.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

#include "crc32.hpp"

namespace finch::document {
namespace {

using base::Result;

// 把uint64按大端写入已预留好的字节位置
void put(std::string &bytes, std::size_t offset, std::uint64_t value, unsigned width) noexcept {
    for (unsigned i = 0; i < width; ++i) {
        const auto octet = static_cast<unsigned char>((value >> (8U * (width - i - 1U))) & 0xffU);
        reinterpret_cast<unsigned char *>(bytes.data())[offset + i] = octet;
    }
}

// 从字节串按大端读取指定位数的uint64
std::uint64_t get(std::string_view bytes, std::size_t offset, unsigned width) noexcept {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i) {
        value = (value << 8U) | static_cast<unsigned char>(bytes[offset + i]);
    }
    return value;
}

// 四个字段：title、content、source、url
constexpr std::size_t field_count = 4;

// 取Document的四个字符串字段，url缺失时返回空视图
std::array<std::string_view, field_count> fields_of(const Document &document) noexcept {
    return {document.title_,
        document.content_,
        document.source_,
        document.url_ ? std::string_view{*document.url_} : std::string_view{}};
}

} // namespace

base::Result<std::string> encode_record(
    const Document &document, const RecordFormatLimits &limits) {
    // 1. 两项预算必须为正
    if (limits.max_field_bytes == 0 || limits.max_record_bytes == 0) {
        return Result<std::string>::failure({"record budgets must be positive", "record.limits"});
    }

    const auto fields = fields_of(document);

    // 2. 计算总长度：头 + 每字段 8 字节长度前缀 + 字段字节
    std::uint64_t total = record_header_bytes;
    for (const auto field : fields) {
        if (field.size() > limits.max_field_bytes) {
            return Result<std::string>::failure({"field exceeds byte budget", "record.length"});
        }
        if (field.size() > std::numeric_limits<std::uint64_t>::max() - total - 8) {
            return Result<std::string>::failure(
                {"record length overflows uint64", "record.length"});
        }
        total += 8 + static_cast<std::uint64_t>(field.size());
    }
    if (total > limits.max_record_bytes) {
        return Result<std::string>::failure({"record exceeds byte budget", "record.length"});
    }
    if (total > std::string{}.max_size()) {
        return Result<std::string>::failure({"record exceeds string capacity", "record.length"});
    }

    // 3. 一次性分配并写入固定头
    std::string bytes(static_cast<std::size_t>(total), '\0');
    bytes.replace(0, 4, "FNDR");
    put(bytes, 4, record_format_version, 2);
    put(bytes, 6, record_header_bytes, 2);
    put(bytes, 8, total, 8);
    put(bytes, 16, document.id_.value(), 8);
    const unsigned flags = document.url_ ? 1U : 0U;
    put(bytes, 24, flags, 1);
    put(bytes, 25, 0, 3);

    // 4. 依次写入字段长度和字段字节
    std::size_t cursor = record_header_bytes;
    for (const auto field : fields) {
        put(bytes, cursor, static_cast<std::uint64_t>(field.size()), 8);
        cursor += 8;
        if (!field.empty()) {
            bytes.replace(cursor, field.size(), field.data(), field.size());
        }
        cursor += field.size();
    }

    // 5. 写入CRC，跳过CRC字段自身
    put(bytes, 28, detail::crc32_skip(bytes, 28, 32), 4);
    return Result<std::string>::success(std::move(bytes));
}

base::Result<RecordFormatInfo> validate_record(
    std::string_view bytes, const RecordFormatLimits &limits) {
    // 1. 两项预算必须为正，长度在预算和最小头长度内
    if (limits.max_field_bytes == 0 || limits.max_record_bytes == 0) {
        return Result<RecordFormatInfo>::failure(
            {"record budgets must be positive", "record.limits"});
    }
    if (bytes.size() > limits.max_record_bytes || bytes.size() < record_header_bytes) {
        return Result<RecordFormatInfo>::failure({"record size outside limits", "record.length"});
    }

    // 2. 固定头检查：魔数、版本、头长、保留字节、flags
    const auto flags = get(bytes, 24, 1);
    if (bytes.substr(0, 4) != "FNDR" || get(bytes, 4, 2) != record_format_version
        || get(bytes, 6, 2) != record_header_bytes || get(bytes, 25, 3) != 0 || flags > 1) {
        return Result<RecordFormatInfo>::failure(
            {"unsupported or invalid header", "record.header"});
    }

    // 3. 声明的总长度必须与实际字节数一致
    if (get(bytes, 8, 8) != static_cast<std::uint64_t>(bytes.size())) {
        return Result<RecordFormatInfo>::failure(
            {"declared length differs from bytes", "record.length"});
    }

    // 4. 逐字段检查长度；url 未提供时长度必须为 0
    std::size_t cursor = record_header_bytes;
    for (std::size_t field = 0; field < field_count; ++field) {
        if (bytes.size() - cursor < 8) {
            return Result<RecordFormatInfo>::failure({"truncated field length", "record.length"});
        }
        const auto length = get(bytes, cursor, 8);
        cursor += 8;
        if (length > limits.max_field_bytes || length > bytes.size() - cursor) {
            return Result<RecordFormatInfo>::failure(
                {"field length outside available bytes or budget", "record.length"});
        }
        if (field == 3 && flags == 0 && length != 0) {
            return Result<RecordFormatInfo>::failure(
                {"absent url has nonempty payload", "record.header"});
        }
        cursor += static_cast<std::size_t>(length);
    }
    if (cursor != bytes.size()) {
        return Result<RecordFormatInfo>::failure({"trailing payload", "record.length"});
    }

    // 5. CRC 校验
    if (get(bytes, 28, 4) != detail::crc32_skip(bytes, 28, 32)) {
        return Result<RecordFormatInfo>::failure({"record checksum mismatch", "record.checksum"});
    }

    return Result<RecordFormatInfo>::success(
        {base::DocumentId{get(bytes, 16, 8)}, static_cast<std::uint64_t>(bytes.size())});
}

base::Result<Document> decode_record(std::string_view bytes, const RecordFormatLimits &limits) {
    // 1. 先完整校验
    auto info = validate_record(bytes, limits);
    if (!info) {
        return Result<Document>::failure(std::move(info).error());
    }

    // 2. 按顺序读出四个字段
    std::array<std::string, field_count> parts;
    std::size_t cursor = record_header_bytes;
    for (std::size_t field = 0; field < field_count; ++field) {
        const auto length = static_cast<std::size_t>(get(bytes, cursor, 8));
        cursor += 8;
        parts[field].assign(bytes.data() + cursor, length);
        cursor += length;
    }

    // 3. 依据 flags 组装 Document
    const bool has_url = get(bytes, 24, 1) != 0;
    return Result<Document>::success(Document{info.value().doc_id,
        std::move(parts[2]),
        std::move(parts[0]),
        std::move(parts[1]),
        has_url ? std::optional<std::string>{std::move(parts[3])} : std::nullopt});
}

} // namespace finch::document
