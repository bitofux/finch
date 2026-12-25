/*
 * PROJECT : FINCH
 * FILE    : document_store.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 文档库与偏移表 
 */

#include <finch/document/document_store.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "crc32.hpp"

namespace finch::document {
namespace {

using base::Result;

constexpr std::uint64_t table_header = 32;                        // 偏移表固定头字节数
constexpr std::uint64_t entry_bytes = 24;                         // 每条表项字节数
constexpr std::uint64_t min_record = record_header_bytes + 4 * 8; // 最小记录长度 64

// 五项预算必须全部为正
bool valid_limits(const DocumentStoreLimits &limits) noexcept {
    return limits.record.max_field_bytes && limits.record.max_record_bytes && limits.max_documents
           && limits.max_library_bytes && limits.max_table_bytes;
}

// 按大端写入
void put(std::string &bytes, std::size_t offset, std::uint64_t value, unsigned width) noexcept {
    for (unsigned i = 0; i < width; ++i) {
        reinterpret_cast<unsigned char *>(bytes.data())[offset + i] =
            static_cast<unsigned char>((value >> (8U * (width - i - 1U))) & 0xffU);
    }
}

// 按大端读取
std::uint64_t get(std::string_view bytes, std::size_t offset, unsigned width) noexcept {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i) {
        value = (value << 8U) | static_cast<unsigned char>(bytes[offset + i]);
    }
    return value;
}

// 计算表编码的总字节数并检查预算：头 + count * 24
Result<std::size_t> wire_size(std::uint64_t count, const DocumentStoreLimits &limits) {
    if (count > limits.max_documents) {
        return Result<std::size_t>::failure({"too many documents", "store.limits"});
    }
    if (count > (std::numeric_limits<std::uint64_t>::max() - table_header) / entry_bytes) {
        return Result<std::size_t>::failure({"table size overflows uint64", "store.table.length"});
    }
    const auto total = table_header + count * entry_bytes;
    if (total > limits.max_table_bytes) {
        return Result<std::size_t>::failure({"table exceeds budget", "store.limits"});
    }
    return Result<std::size_t>::success(static_cast<std::size_t>(total));
}

} // namespace

base::Result<void> validate_offset_table(
    const OffsetTable &table, const DocumentStoreLimits &limits) {
    // 1. 预算必须为正
    if (!valid_limits(limits)) {
        return Result<void>::failure({"budgets must be positive", "store.limits"});
    }

    // 2. 表项数与表字节数在预算内
    auto size = wire_size(static_cast<std::uint64_t>(table.entries.size()), limits);
    if (!size) {
        return Result<void>::failure(std::move(size).error());
    }
    if (table.library_bytes > limits.max_library_bytes) {
        return Result<void>::failure({"library exceeds budget", "store.limits"});
    }

    // 3. 表项按 DocumentId 严格递增，每条区间在记录库范围内
    std::vector<const OffsetEntry *> physical;
    physical.reserve(table.entries.size());
    for (std::size_t i = 0; i < table.entries.size(); ++i) {
        const auto &entry = table.entries[i];
        if (i > 0 && !(table.entries[i - 1].doc_id < entry.doc_id)) {
            return Result<void>::failure(
                {"identities must be strictly increasing", "store.table.order"});
        }
        if (entry.length < min_record || entry.length > limits.record.max_record_bytes
            || entry.offset > table.library_bytes
            || entry.length > table.library_bytes - entry.offset) {
            return Result<void>::failure(
                {"record interval outside library or budget", "store.table.range"});
        }
        physical.push_back(&entry);
    }

    // 4. 按物理偏移排序后必须从 0 无洞、无重叠地覆盖整个记录库
    std::sort(physical.begin(), physical.end(), [](const auto *a, const auto *b) {
        return a->offset < b->offset;
    });
    std::uint64_t cursor = 0;
    for (const auto *entry : physical) {
        if (entry->offset != cursor) {
            return Result<void>::failure(
                {"library has holes or overlapping records", "store.table.range"});
        }
        cursor += entry->length;
    }
    if (cursor != table.library_bytes) {
        return Result<void>::failure(
            {"table does not cover complete library", "store.table.range"});
    }

    return Result<void>::success();
}

base::Result<std::string> encode_offset_table(
    const OffsetTable &table, const DocumentStoreLimits &limits) {
    // 1. 先校验表有效
    auto valid = validate_offset_table(table, limits);
    if (!valid) {
        return Result<std::string>::failure(std::move(valid).error());
    }

    // 2. 分配并写固定头
    const auto count = static_cast<std::uint64_t>(table.entries.size());
    const auto size = wire_size(count, limits).value();
    std::string bytes(size, '\0');
    bytes.replace(0, 4, "FNDI");
    put(bytes, 4, offset_table_version, 2);
    put(bytes, 6, table_header, 2);
    put(bytes, 8, count, 8);
    put(bytes, 16, table.library_bytes, 8);

    // 3. 写每条表项：doc_id、offset、length
    std::size_t cursor = static_cast<std::size_t>(table_header);
    for (const auto &entry : table.entries) {
        put(bytes, cursor, entry.doc_id.value(), 8);
        put(bytes, cursor + 8, entry.offset, 8);
        put(bytes, cursor + 16, entry.length, 8);
        cursor += static_cast<std::size_t>(entry_bytes);
    }

    // 4. 写 CRC，跳过 CRC 字段自身
    put(bytes, 24, detail::crc32_skip(bytes, 24, 28), 4);
    return Result<std::string>::success(std::move(bytes));
}

base::Result<OffsetTable> decode_offset_table(
    std::string_view bytes, const DocumentStoreLimits &limits) {
    // 1. 预算与字节数
    if (!valid_limits(limits)) {
        return Result<OffsetTable>::failure({"budgets must be positive", "store.limits"});
    }
    if (bytes.size() < table_header || bytes.size() > limits.max_table_bytes) {
        return Result<OffsetTable>::failure({"table size outside limits", "store.table.length"});
    }

    // 2. 固定头检查
    if (bytes.substr(0, 4) != "FNDI" || get(bytes, 4, 2) != offset_table_version
        || get(bytes, 6, 2) != table_header || get(bytes, 28, 4) != 0) {
        return Result<OffsetTable>::failure({"unsupported table header", "store.table.header"});
    }

    // 3. 条目数与字节数匹配
    auto size = wire_size(get(bytes, 8, 8), limits);
    if (!size) {
        return Result<OffsetTable>::failure(std::move(size).error());
    }
    if (size.value() != bytes.size()) {
        return Result<OffsetTable>::failure({"table count/length mismatch", "store.table.length"});
    }

    // 4. CRC 校验
    if (get(bytes, 24, 4) != detail::crc32_skip(bytes, 24, 28)) {
        return Result<OffsetTable>::failure({"table checksum mismatch", "store.table.checksum"});
    }

    // 5. 解码表项并完整校验
    OffsetTable table{{}, get(bytes, 16, 8)};
    if (table.library_bytes > limits.max_library_bytes) {
        return Result<OffsetTable>::failure({"library exceeds budget", "store.limits"});
    }
    table.entries.reserve((bytes.size() - table_header) / entry_bytes);
    for (std::size_t cursor = static_cast<std::size_t>(table_header); cursor < bytes.size();
        cursor += static_cast<std::size_t>(entry_bytes)) {
        table.entries.push_back({base::DocumentId{get(bytes, cursor, 8)},
            get(bytes, cursor + 8, 8),
            get(bytes, cursor + 16, 8)});
    }
    auto valid = validate_offset_table(table, limits);
    if (!valid) {
        return Result<OffsetTable>::failure(std::move(valid).error());
    }
    return Result<OffsetTable>::success(std::move(table));
}

} // namespace finch::document
