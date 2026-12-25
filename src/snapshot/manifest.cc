/*
 * PROJECT : FINCH
 * FILE    : manifest.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 快照清单 
 */

#include <finch/snapshot/manifest.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <finch/base/decimal.hpp>

#include "finch/snapshot/manifest.hpp"

namespace finch::snapshot {
namespace {

using base::Result;

// manifest 允许的 payload 字节数下界：documents.bin 每条记录至少 64 字节
constexpr std::uint64_t min_record_bytes = 64;
constexpr std::uint64_t offset_table_header = 32;
constexpr std::uint64_t offset_entry_bytes = 24;

bool configured(const ManifestLimits &limits) noexcept {
    return limits.max_manifest_bytes && limits.max_file_bytes && limits.max_total_file_bytes;
}

// 64 位小写 hex 摘要
bool digest(std::string_view s) noexcept {
    return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

// 构建版本名：1–128 字节 [A-Za-z0-9._+-]
bool build_name(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 128 && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
               || c == '.' || c == '_' || c == '+' || c == '-';
    });
}

// 从输入头部切出一行并按单个空格拆字段；多行、空字段、\r\t\0 都拒绝
bool line(std::string_view &input, std::vector<std::string_view> &parts, std::size_t count) {
    const auto end = input.find('\n');
    if (end == std::string_view::npos) {
        return false;
    }
    auto s = input.substr(0, end);
    input.remove_prefix(end + 1);
    parts.clear();
    while (true) {
        const auto space = s.find(' ');
        auto p = s.substr(0, space);
        if (p.empty() || p.find_first_of("\r\t\0", 0, 3) != std::string_view::npos
            || parts.size() == count) {
            return false;
        }
        parts.push_back(p);
        if (space == std::string_view::npos) {
            break;
        }
        s.remove_prefix(space + 1);
    }
    return parts.size() == count;
}

// 32 位循环右移，供 SHA-256 使用
std::uint32_t rotate(std::uint32_t v, unsigned n) noexcept {
    return (v >> n) | (v << (32 - n));
}

// SHA-256 对单个 64 字节块做压缩
void compress(std::array<std::uint32_t, 8> &h, const std::array<unsigned char, 64> &block) {
    constexpr std::array<std::uint32_t, 64> k{{0x428a2f98,
        0x71374491,
        0xb5c0fbcf,
        0xe9b5dba5,
        0x3956c25b,
        0x59f111f1,
        0x923f82a4,
        0xab1c5ed5,
        0xd807aa98,
        0x12835b01,
        0x243185be,
        0x550c7dc3,
        0x72be5d74,
        0x80deb1fe,
        0x9bdc06a7,
        0xc19bf174,
        0xe49b69c1,
        0xefbe4786,
        0x0fc19dc6,
        0x240ca1cc,
        0x2de92c6f,
        0x4a7484aa,
        0x5cb0a9dc,
        0x76f988da,
        0x983e5152,
        0xa831c66d,
        0xb00327c8,
        0xbf597fc7,
        0xc6e00bf3,
        0xd5a79147,
        0x06ca6351,
        0x14292967,
        0x27b70a85,
        0x2e1b2138,
        0x4d2c6dfc,
        0x53380d13,
        0x650a7354,
        0x766a0abb,
        0x81c2c92e,
        0x92722c85,
        0xa2bfe8a1,
        0xa81a664b,
        0xc24b8b70,
        0xc76c51a3,
        0xd192e819,
        0xd6990624,
        0xf40e3585,
        0x106aa070,
        0x19a4c116,
        0x1e376c08,
        0x2748774c,
        0x34b0bcb5,
        0x391c0cb3,
        0x4ed8aa4a,
        0x5b9cca4f,
        0x682e6ff3,
        0x748f82ee,
        0x78a5636f,
        0x84c87814,
        0x8cc70208,
        0x90befffa,
        0xa4506ceb,
        0xbef9a3f7,
        0xc67178f2}};
    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0; i < 16; ++i) {
        for (std::size_t j = 0; j < 4; ++j) {
            w[i] = (w[i] << 8) | block[4 * i + j];
        }
    }
    for (std::size_t i = 16; i < 64; ++i) {
        const auto x = w[i - 15];
        const auto y = w[i - 2];
        w[i] = w[i - 16] + (rotate(x, 7) ^ rotate(x, 18) ^ (x >> 3)) + w[i - 7]
               + (rotate(y, 17) ^ rotate(y, 19) ^ (y >> 10));
    }
    auto a = h[0];
    auto b = h[1];
    auto c = h[2];
    auto d = h[3];
    auto e = h[4];
    auto f = h[5];
    auto g = h[6];
    auto v = h[7];
    for (std::size_t i = 0; i < 64; ++i) {
        const auto t1 = v + (rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25)) + ((e & f) ^ ((~e) & g))
                        + k[i] + w[i];
        const auto t2 =
            (rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        v = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += v;
}

} // namespace

namespace {

constexpr auto uint64_max = std::numeric_limits<std::uint64_t>::max();

// 搜索与推荐两组统计各自内部自洽（两者不要求相等）
bool statistics_consistent(const Manifest &m) noexcept {
    const auto &s = m.search;
    const auto &r = m.recommendation;
    const bool search_ok =
        s.terms <= s.postings && s.postings <= s.total_tokens
        && !(s.documents == 0 && s.total_tokens != 0) && (s.terms == 0) == (s.total_tokens == 0)
        && (s.postings == 0) == (s.total_tokens == 0)
        && !(s.terms && s.documents <= uint64_max / s.terms && s.postings > s.documents * s.terms);
    const bool recommendation_ok =
        r.terms <= r.total_tokens && !(r.documents == 0 && r.total_tokens != 0)
        && (r.terms == 0) == (r.total_tokens == 0) && (r.characters == 0) == (r.terms == 0)
        && (r.character_links == 0) == (r.terms == 0) && r.character_links >= r.terms
        && r.characters <= r.character_links;
    return search_ok && recommendation_ok;
}

// 校验六个部件：格式版本、摘要、与文档数相关的长度、单文件与总字节预算
base::Result<void> validate_files(const Manifest &m, const ManifestLimits &limits) {
    const auto documents = m.search.documents;
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < m.files.size(); ++i) {
        const auto &f = m.files[i];
        if (f.format_version != artifact_layout[i].version) {
            return Result<void>::failure({"unsupported artifact format", "manifest.version"});
        }
        if (!digest(f.sha256)) {
            return Result<void>::failure({"invalid artifact digest", "manifest.metadata"});
        }
        // documents.bin 每条记录至少 64 字节；offsets.bin 恰好 32 + 24*N；其余非空
        const bool length_ok =
            i == 0   ? (documents != 0 || f.bytes == 0) && f.bytes >= min_record_bytes * documents
            : i == 1 ? f.bytes == offset_table_header + offset_entry_bytes * documents
                     : f.bytes != 0;
        if (!length_ok) {
            return Result<void>::failure(
                {"artifact size inconsistent with document layout or empty encoding",
                    "manifest.length"});
        }
        if (f.bytes > limits.max_file_bytes) {
            return Result<void>::failure({"artifact budget exceeded", "manifest.file_bytes"});
        }
        if (f.bytes > uint64_max - total) {
            return Result<void>::failure({"total artifact bytes overflow", "manifest.overflow"});
        }
        total += f.bytes;
        if (total > limits.max_total_file_bytes) {
            return Result<void>::failure(
                {"total artifact budget exceeded", "manifest.total_bytes"});
        }
    }
    return Result<void>::success();
}

} // namespace

base::Result<void> validate_manifest(const Manifest &m, const ManifestLimits &limits) {
    // 1. 三项预算必须为正
    if (!configured(limits)) {
        return Result<void>::failure({"three positive limits required", "manifest.limits"});
    }

    // 2. 构建版本和四个摘要的格式
    if (!build_name(m.build_version) || !digest(m.search_provenance.input_sha256)
        || !digest(m.search_provenance.config_sha256)
        || !digest(m.recommendation_provenance.input_sha256)
        || !digest(m.recommendation_provenance.config_sha256)) {
        return Result<void>::failure(
            {"invalid build identity or provenance digest", "manifest.metadata"});
    }

    // 3. 两支统计内部自洽
    if (!statistics_consistent(m)) {
        return Result<void>::failure(
            {"inconsistent independent search or recommendation statistics",
                "manifest.statistics"});
    }

    // 4. 文档数对应的编码尺寸不溢出
    if (m.search.documents > (uint64_max - offset_table_header) / offset_entry_bytes
        || m.search.documents > uint64_max / min_record_bytes) {
        return Result<void>::failure(
            {"document encoding size cannot fit uint64", "manifest.overflow"});
    }

    // 5. 六个文件声明
    return validate_files(m, limits);
}

base::Result<std::string> serialize_manifest(const Manifest &m, const ManifestLimits &limits) {
    // 1. 先完整验证清单
    auto valid = validate_manifest(m, limits);
    if (!valid) {
        return Result<std::string>::failure(std::move(valid).error());
    }

    // 2. 按固定行序拼接规范文本，每步检查字节预算
    std::string out;
    bool ok = true;
    const auto append = [&](std::string_view s) {
        if (!ok || s.size() > limits.max_manifest_bytes - out.size()) {
            ok = false;
        } else {
            out.append(s);
        }
    };

    append("FINCH-SNAPSHOT 1\nI ");
    append(base::decimal(m.snapshot.value()));
    append(" ");
    append(m.build_version);
    append("\nS ");
    for (const auto n : std::array<std::uint64_t, 4>{
             m.search.documents, m.search.terms, m.search.total_tokens, m.search.postings}) {
        append(base::decimal(n));
        append(" ");
    }
    append("1 ");
    append(m.search_provenance.input_sha256);
    append(" ");
    append(m.search_provenance.config_sha256);
    append("\nR ");
    for (const auto n : std::array<std::uint64_t, 5>{m.recommendation.documents,
             m.recommendation.terms,
             m.recommendation.total_tokens,
             m.recommendation.characters,
             m.recommendation.character_links}) {
        append(base::decimal(n));
        append(" ");
    }
    append(m.recommendation_provenance.input_sha256);
    append(" ");
    append(m.recommendation_provenance.config_sha256);
    append("\n");
    for (std::size_t i = 0; i < m.files.size(); ++i) {
        append("F ");
        append(artifact_layout[i].name);
        append(" ");
        append(base::decimal(m.files[i].format_version));
        append(" ");
        append(base::decimal(m.files[i].bytes));
        append(" ");
        append(m.files[i].sha256);
        append("\n");
    }
    if (!ok) {
        return Result<std::string>::failure({"manifest output budget exceeded", "manifest.bytes"});
    }
    return Result<std::string>::success(std::move(out));
}

base::Result<Manifest> parse_manifest(std::string_view bytes, const ManifestLimits &limits) {
    // 1. 预算与长度
    if (!configured(limits)) {
        return Result<Manifest>::failure({"three positive limits required", "manifest.limits"});
    }
    if (bytes.size() > limits.max_manifest_bytes) {
        return Result<Manifest>::failure({"manifest input budget exceeded", "manifest.bytes"});
    }

    std::vector<std::string_view> p;
    p.reserve(8);
    std::uint64_t n = 0;
    const auto syntax = [] {
        return Result<Manifest>::failure(
            {"require one complete canonical manifest", "manifest.syntax"});
    };

    // 2. 头部：FINCH-SNAPSHOT <格式版本>
    if (!line(bytes, p, 2) || p[0] != "FINCH-SNAPSHOT" || !base::parse_decimal(p[1], n)) {
        return syntax();
    }
    if (n != manifest_format_version) {
        return Result<Manifest>::failure({"unsupported manifest format", "manifest.version"});
    }

    // 3. I 行：版本号 + 构建版本
    if (!line(bytes, p, 3) || p[0] != "I" || !base::parse_decimal(p[1], n)) {
        return syntax();
    }
    if (!build_name(p[2])) {
        return Result<Manifest>::failure({"invalid build identity", "manifest.metadata"});
    }
    Manifest m{base::SnapshotVersion{n}, std::string(p[2]), {}, {}, {}, {}, {}};

    // 4. S 行：搜索统计 + 权重策略版本 1 + 搜索摘要
    if (!line(bytes, p, 8) || p[0] != "S" || !base::parse_decimal(p[1], m.search.documents)
        || !base::parse_decimal(p[2], m.search.terms)
        || !base::parse_decimal(p[3], m.search.total_tokens)
        || !base::parse_decimal(p[4], m.search.postings) || !base::parse_decimal(p[5], n)) {
        return syntax();
    }
    if (n != 1) {
        return Result<Manifest>::failure({"unsupported weight policy", "manifest.version"});
    }
    if (!digest(p[6]) || !digest(p[7])) {
        return Result<Manifest>::failure({"invalid search provenance digest", "manifest.metadata"});
    }
    m.search_provenance = {std::string(p[6]), std::string(p[7])};

    // 5. R 行：推荐统计 + 推荐摘要
    if (!line(bytes, p, 8) || p[0] != "R" || !base::parse_decimal(p[1], m.recommendation.documents)
        || !base::parse_decimal(p[2], m.recommendation.terms)
        || !base::parse_decimal(p[3], m.recommendation.total_tokens)
        || !base::parse_decimal(p[4], m.recommendation.characters)
        || !base::parse_decimal(p[5], m.recommendation.character_links)) {
        return syntax();
    }
    if (!digest(p[6]) || !digest(p[7])) {
        return Result<Manifest>::failure(
            {"invalid recommendation provenance digest", "manifest.metadata"});
    }
    m.recommendation_provenance = {std::string(p[6]), std::string(p[7])};

    // 6. 六行 F：文件名、格式版本、字节数、SHA-256，顺序固定
    for (std::size_t i = 0; i < m.files.size(); ++i) {
        if (!line(bytes, p, 5) || p[0] != "F" || p[1] != artifact_layout[i].name
            || !base::parse_decimal(p[2], n) || !base::parse_decimal(p[3], m.files[i].bytes)) {
            return syntax();
        }
        if (n != artifact_layout[i].version) {
            return Result<Manifest>::failure({"unsupported artifact format", "manifest.version"});
        }
        if (!digest(p[4])) {
            return Result<Manifest>::failure({"invalid artifact digest", "manifest.metadata"});
        }
        m.files[i].format_version = static_cast<std::uint32_t>(n);
        m.files[i].sha256 = std::string(p[4]);
    }

    // 7. 不允许尾随内容，并完整校验
    if (!bytes.empty()) {
        return syntax();
    }
    auto valid = validate_manifest(m, limits);
    if (!valid) {
        return Result<Manifest>::failure(std::move(valid).error());
    }
    return Result<Manifest>::success(std::move(m));
}

base::Result<std::string> sha256_bytes(std::string_view bytes) {
    // 1. 长度检查：输入位数须能用 uint64 表示
    if (bytes.size() > std::numeric_limits<std::uint64_t>::max() / 8) {
        return Result<std::string>::failure(
            {"SHA256 bit length cannot fit uint64", "manifest.hash_length"});
    }

    // 2. 初始哈希值
    std::array<std::uint32_t, 8> h{{0x6a09e667,
        0xbb67ae85,
        0x3c6ef372,
        0xa54ff53a,
        0x510e527f,
        0x9b05688c,
        0x1f83d9ab,
        0x5be0cd19}};
    const auto bit_length = static_cast<std::uint64_t>(bytes.size()) * 8;
    std::array<unsigned char, 64> block{};

    // 3. 逐 64 字节块压缩
    while (bytes.size() >= 64) {
        for (std::size_t i = 0; i < 64; ++i) {
            block[i] = static_cast<unsigned char>(bytes[i]);
        }
        compress(h, block);
        bytes.remove_prefix(64);
    }

    // 4. 填充：0x80、零字节、64 位大端比特长度
    block.fill(0);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        block[i] = static_cast<unsigned char>(bytes[i]);
    }
    block[bytes.size()] = 0x80;
    if (bytes.size() >= 56) {
        compress(h, block);
        block.fill(0);
    }
    for (std::size_t i = 0; i < 8; ++i) {
        block[63 - i] = static_cast<unsigned char>(bit_length >> (8 * i));
    }
    compress(h, block);

    // 5. 转成 64 位小写 hex
    constexpr char hex[] = "0123456789abcdef";
    std::string result(64, '0');
    for (std::size_t i = 0; i < h.size(); ++i) {
        for (std::size_t j = 0; j < 8; ++j) {
            result[8 * i + j] = hex[(h[i] >> ((7 - j) * 4)) & 15U];
        }
    }
    return Result<std::string>::success(std::move(result));
}

base::Result<void> verify_artifact(
    const Manifest &m, Artifact role, std::string_view bytes, const ManifestLimits &limits) {
    // 1. 先验证 manifest 本身
    auto valid = validate_manifest(m, limits);
    if (!valid) {
        return Result<void>::failure(std::move(valid).error());
    }

    // 2. 角色范围
    const auto i = static_cast<std::size_t>(role);
    if (i >= m.files.size()) {
        return Result<void>::failure({"unknown artifact role", "manifest.role"});
    }

    // 3. 长度与 SHA-256
    if (bytes.size() != m.files[i].bytes) {
        return Result<void>::failure({"payload byte length differs", "manifest.length"});
    }
    auto hash = sha256_bytes(bytes);
    if (!hash) {
        return Result<void>::failure(std::move(hash).error());
    }
    if (hash.value() != m.files[i].sha256) {
        return Result<void>::failure({"payload SHA256 differs", "manifest.checksum"});
    }
    return Result<void>::success();
}

base::Result<std::string> completion_marker(std::string_view bytes, const ManifestLimits &limits) {
    // 1. 完整解析 manifest
    auto m = parse_manifest(bytes, limits);
    if (!m) {
        return Result<std::string>::failure(std::move(m).error());
    }

    // 2. 计算 manifest 的 SHA-256 并生成完成标记
    auto hash = sha256_bytes(bytes);
    if (!hash) {
        return Result<std::string>::failure(std::move(hash).error());
    }
    return Result<std::string>::success("FINCH-COMPLETE 1 "
                                        + base::decimal(m.value().snapshot.value()) + " "
                                        + hash.value() + "\n");
}

base::Result<void> verify_completion(
    std::string_view bytes, std::string_view marker, const ManifestLimits &limits) {
    auto expected = completion_marker(bytes, limits);
    if (!expected) {
        return Result<void>::failure(std::move(expected).error());
    }
    if (marker != expected.value()) {
        return Result<void>::failure(
            {"require exact marker bound to manifest bytes", "manifest.completion"});
    }
    return Result<void>::success();
}

} // namespace finch::snapshot
