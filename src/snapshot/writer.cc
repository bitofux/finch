/*
 * PROJECT : FINCH
 * FILE    : writer.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 快照写出与原子发布 
 */
#include <finch/snapshot/writer.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <sys/random.h>
#include <sys/stat.h>
#include <system_error>
#include <type_traits>
#include <unistd.h>
#include <utility>
#include <vector>

#include <finch/base/decimal.hpp>
#include <finch/index/posting.hpp>

#include "snapshot_files.hpp"

namespace finch::snapshot {
namespace {

using base::Result;
constexpr char hex_digits[] = "0123456789abcdef";
using detail::Directory;
using detail::Fd;
constexpr const auto &file_names = detail::file_names;

// documents.bin 每条记录的最小字节数：32 字节头 + 4 个字段的 8 字节长度
constexpr std::uint64_t min_record_bytes = finch::document::record_header_bytes + 4 * 8;

template <typename T>
Result<T> fail(std::string message, std::string context) {
    return Result<T>::failure({std::move(message), std::move(context)});
}

template <typename T>
Result<T> io_error(int code, std::string context, std::string_view temp = {}) {
    auto message = std::error_code{code, std::generic_category()}.message();
    if (!temp.empty()) {
        message += "; retained temp directory: ";
        message.append(temp);
    }
    return Result<T>::failure({std::move(message), std::move(context)});
}

// 八项预算必须全部为正
bool positive_limits(const SnapshotWriteLimits &v) noexcept {
    const auto &d = v.documents;
    return d.record.max_field_bytes && d.record.max_record_bytes && d.max_documents
           && d.max_library_bytes && d.max_table_bytes && v.manifest.max_manifest_bytes
           && v.manifest.max_file_bytes && v.manifest.max_total_file_bytes;
}

// 把父路径拆成组件，拒绝空路径、NUL 和 ..
Result<std::vector<std::string>> path_components(const std::string &path) {
    if (path.empty() || path.find('\0') != std::string::npos) {
        return fail<std::vector<std::string>>(
            "output parent path is empty or contains NUL", "writer.path");
    }
    std::vector<std::string> components;
    std::size_t start = 0;
    while (start < path.size()) {
        const auto end = path.find('/', start);
        const auto part = path.substr(start, end == std::string::npos ? end : end - start);
        if (part == "..") {
            return fail<std::vector<std::string>>(
                "output path must not contain '..' component", "writer.path");
        }
        if (!part.empty() && part != ".") {
            components.push_back(part);
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return Result<std::vector<std::string>>::success(std::move(components));
}

// 逐组件打开父目录，不跟随符号链接
Result<Fd> open_parent(bool absolute, const std::vector<std::string> &components) {
    constexpr int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW;
    int fd;
    do {
        fd = ::openat(AT_FDCWD, absolute ? "/" : ".", flags, 0);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return io_error<Fd>(errno, "writer.open");
    }

    Fd current{fd};
    for (const auto &component : components) {
        do {
            fd = ::openat(current.value, component.c_str(), flags, 0);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            return io_error<Fd>(errno, "writer.open");
        }
        Fd next{fd};
        if (current.close_checked() < 0) {
            return io_error<Fd>(errno, "writer.close");
        }
        current.value = next.release();
    }
    return Result<Fd>::success(std::move(current));
}

// 受字节预算约束的文本拼接器
struct Text final {
    std::string bytes;   // 已拼接的文本
    std::uint64_t limit; // 字节预算

    bool append(std::string_view value) {
        if (value.size() > limit - static_cast<std::uint64_t>(bytes.size())) {
            return false;
        }
        bytes.append(value);
        return true;
    }

    bool number(std::uint64_t value) {
        std::array<char, 20> digits{};
        const auto result = std::to_chars(digits.data(), digits.data() + digits.size(), value);
        return append({digits.data(), static_cast<std::size_t>(result.ptr - digits.data())});
    }

    bool hex(std::string_view word) {
        if (word.size() > (limit - static_cast<std::uint64_t>(bytes.size())) / 2) {
            return false;
        }
        for (const unsigned char c : word) {
            bytes.push_back(hex_digits[c >> 4U]);
            bytes.push_back(hex_digits[c & 15U]);
        }
        return true;
    }
};

// 搜索词表文本：FINCH-LEXICON 1 / S <词数> / T <TermId> <词键hex>
Result<std::string> encode_lexicon(const finch::index::Lexicon &lexicon, std::uint64_t limit) {
    Text text{{}, limit};
    const auto &terms = lexicon.terms();
    if (!text.append("FINCH-LEXICON 1\nS ") || !text.number(terms.size()) || !text.append("\n")) {
        return fail<std::string>("lexicon encoding exceeds byte budget", "writer.bytes");
    }
    for (std::size_t i = 0; i < terms.size(); ++i) {
        if (!text.append("T ") || !text.number(i) || !text.append(" ") || !text.hex(terms[i])
            || !text.append("\n")) {
            return fail<std::string>("lexicon encoding exceeds byte budget", "writer.bytes");
        }
    }
    return Result<std::string>::success(std::move(text.bytes));
}

// 推荐词典文本：FINCH-RECOMMENDATION 1 / S 交付数 累计次数 词数 / T TermId 词键hex 累计次数
Result<std::string> encode_dictionary(
    const finch::index::RecommendationDictionary &dictionary, std::uint64_t limit) {
    Text text{{}, limit};
    const auto &terms = dictionary.lexicon().terms();
    if (!text.append("FINCH-RECOMMENDATION 1\nS ") || !text.number(dictionary.documents())
        || !text.append(" ") || !text.number(dictionary.total_tokens()) || !text.append(" ")
        || !text.number(terms.size()) || !text.append("\n")) {
        return fail<std::string>("recommendation encoding exceeds byte budget", "writer.bytes");
    }
    for (std::size_t i = 0; i < terms.size(); ++i) {
        if (!text.append("T ") || !text.number(i) || !text.append(" ") || !text.hex(terms[i])
            || !text.append(" ") || !text.number(dictionary.frequencies()[i])
            || !text.append("\n")) {
            return fail<std::string>("recommendation encoding exceeds byte budget", "writer.bytes");
        }
    }
    return Result<std::string>::success(std::move(text.bytes));
}

// 字符索引文本：FINCH-CHARACTERS 1 / S 字符数 关系数 / C 标量 TermId...
Result<std::string> encode_characters(const finch::index::RecommendationDictionary &dictionary,
    std::uint64_t links,
    std::uint64_t limit) {
    Text text{{}, limit};
    if (!text.append("FINCH-CHARACTERS 1\nS ") || !text.number(dictionary.characters().size())
        || !text.append(" ") || !text.number(links) || !text.append("\n")) {
        return fail<std::string>("characters encoding exceeds byte budget", "writer.bytes");
    }
    for (const auto &[scalar, ids] : dictionary.characters()) {
        if (!text.append("C ") || !text.number(static_cast<std::uint32_t>(scalar))) {
            return fail<std::string>("characters encoding exceeds byte budget", "writer.bytes");
        }
        for (const auto id : ids) {
            if (!text.append(" ") || !text.number(id.value())) {
                return fail<std::string>("characters encoding exceeds byte budget", "writer.bytes");
            }
        }
        if (!text.append("\n")) {
            return fail<std::string>("characters encoding exceeds byte budget", "writer.bytes");
        }
    }
    return Result<std::string>::success(std::move(text.bytes));
}

// 八个文件的字节内容与最终清单
struct Bundle final {
    std::array<std::string, 8> bytes; // 0..5 payload，6 manifest，7 COMPLETE
    Manifest manifest;                // 最终清单
};

// 记录须与搜索集合的文档身份一一对应；返回按 ID 排序的记录指针
Result<std::vector<const finch::document::Document *>> match_records(
    const std::vector<finch::document::Document> &records,
    const finch::index::InvertedIndex &raw,
    const SnapshotWriteLimits &limits) {
    using Ordered = Result<std::vector<const finch::document::Document *>>;
    if (records.size() > limits.documents.max_documents
        || records.size() != raw.documents().size()) {
        return fail<std::vector<const finch::document::Document *>>(
            "record count exceeds budget or differs from search index", "writer.documents");
    }
    std::vector<const finch::document::Document *> ordered;
    ordered.reserve(records.size());
    for (const auto &record : records) {
        ordered.push_back(&record);
    }
    std::sort(ordered.begin(), ordered.end(), [](const auto *a, const auto *b) {
        return a->id_ < b->id_;
    });
    for (std::size_t i = 0; i < ordered.size(); ++i) {
        if (ordered[i]->id_ != raw.documents()[i].document_id) {
            return fail<std::vector<const finch::document::Document *>>(
                "record identities differ from search document set or are duplicated",
                "writer.identity");
        }
    }
    return Ordered::success(std::move(ordered));
}

// 字符索引的总关系数（所有字符列表长度之和）
Result<std::uint64_t> character_links(const finch::index::RecommendationDictionary &rec) {
    std::uint64_t links = 0;
    for (const auto &entry : rec.characters()) {
        const auto count = static_cast<std::uint64_t>(entry.second.size());
        if (count > std::numeric_limits<std::uint64_t>::max() - links) {
            return fail<std::uint64_t>("character link count overflows uint64", "writer.bytes");
        }
        links += count;
    }
    return Result<std::uint64_t>::success(links);
}

// 编码文档库并同时生成偏移表条目
Result<finch::document::OffsetTable> encode_library(
    const std::vector<const finch::document::Document *> &ordered,
    const SnapshotWriteLimits &limits,
    std::string &library) {
    const auto library_limit = std::min({limits.documents.max_library_bytes,
        limits.manifest.max_file_bytes,
        limits.manifest.max_total_file_bytes});
    finch::document::OffsetTable offsets{{}, 0};
    for (const auto *record : ordered) {
        const auto remaining = library_limit - static_cast<std::uint64_t>(library.size());
        if (remaining < min_record_bytes) {
            return fail<finch::document::OffsetTable>(
                "document library exceeds byte budget", "writer.bytes");
        }
        auto bytes = finch::document::encode_record(*record,
            {limits.documents.record.max_field_bytes,
                std::min(limits.documents.record.max_record_bytes, remaining)});
        if (!bytes) {
            return Result<finch::document::OffsetTable>::failure(std::move(bytes).error());
        }
        offsets.entries.push_back({record->id_,
            static_cast<std::uint64_t>(library.size()),
            static_cast<std::uint64_t>(bytes.value().size())});
        library += bytes.value();
    }
    offsets.library_bytes = library.size();
    return Result<finch::document::OffsetTable>::success(std::move(offsets));
}

// 第 role(1..5) 个 payload：偏移表、搜索词表、权重、推荐词典、字符索引
Result<std::string> encode_payload(std::size_t role,
    std::uint64_t available,
    const finch::document::OffsetTable &offsets,
    const finch::index::WeightedIndex &search,
    const finch::index::RecommendationDictionary &rec,
    std::uint64_t links,
    const SnapshotWriteLimits &limits) {
    switch (role) {
        case 1: {
            auto table_limits = limits.documents;
            table_limits.max_table_bytes = std::min(table_limits.max_table_bytes, available);
            return finch::document::encode_offset_table(offsets, table_limits);
        }
        case 2:
            return encode_lexicon(search.raw_index().lexicon(), available);
        case 3:
            return search.serialize({available});
        case 4:
            return encode_dictionary(rec, available);
        default:
            return encode_characters(rec, links, available);
    }
}

// 编码全部八个文件
Result<Bundle> encode(const std::vector<finch::document::Document> &records,
    const finch::index::WeightedIndex &search,
    const finch::index::RecommendationDictionary &rec,
    const SnapshotMetadata &metadata,
    const SnapshotWriteLimits &limits) {
    // 1. 核对记录与搜索索引的文档身份
    const auto &raw = search.raw_index();
    const auto stats = raw.statistics();
    auto ordered = match_records(records, raw, limits);
    if (!ordered) {
        return Result<Bundle>::failure(std::move(ordered).error());
    }
    auto links = character_links(rec);
    if (!links) {
        return Result<Bundle>::failure(std::move(links).error());
    }

    // 2. 先填 manifest 中除文件摘要以外的字段
    Bundle bundle{{},
        Manifest{metadata.snapshot,
            metadata.build_version,
            {stats.documents,
                static_cast<std::uint64_t>(raw.lexicon().terms().size()),
                stats.total_tokens,
                stats.total_postings},
            metadata.search_provenance,
            {rec.documents(),
                static_cast<std::uint64_t>(rec.lexicon().terms().size()),
                rec.total_tokens(),
                static_cast<std::uint64_t>(rec.characters().size()),
                links.value()},
            metadata.recommendation_provenance,
            {}}};
    auto &payloads = bundle.bytes;

    // 3. 文档库 documents.bin 与偏移表 offsets.bin
    auto offsets = encode_library(ordered.value(), limits, payloads[0]);
    if (!offsets) {
        return Result<Bundle>::failure(std::move(offsets).error());
    }
    std::uint64_t total = offsets.value().library_bytes;

    // 4. 其余五个 payload，每个都限制在剩余总预算内
    for (std::size_t role = 1; role < 6; ++role) {
        const auto available =
            std::min(limits.manifest.max_file_bytes, limits.manifest.max_total_file_bytes - total);
        if (available == 0) {
            return fail<Bundle>("complete snapshot exceeds total byte budget", "writer.bytes");
        }
        auto bytes =
            encode_payload(role, available, offsets.value(), search, rec, links.value(), limits);
        if (!bytes) {
            return Result<Bundle>::failure(std::move(bytes).error());
        }
        total += static_cast<std::uint64_t>(bytes.value().size());
        payloads[role] = std::move(bytes).value();
    }

    // 5. 计算六个 payload 的 SHA-256 并生成 manifest.txt
    for (std::size_t i = 0; i < 6; ++i) {
        auto hash = sha256_bytes(payloads[i]);
        if (!hash) {
            return Result<Bundle>::failure(std::move(hash).error());
        }
        bundle.manifest.files[i] = {artifact_layout[i].version,
            static_cast<std::uint64_t>(payloads[i].size()),
            std::move(hash).value()};
    }
    auto manifest = serialize_manifest(bundle.manifest, limits.manifest);
    if (!manifest) {
        return Result<Bundle>::failure(std::move(manifest).error());
    }
    payloads[6] = std::move(manifest).value();

    // 6. 由 manifest 字节生成 COMPLETE
    auto marker = completion_marker(payloads[6], limits.manifest);
    if (!marker) {
        return Result<Bundle>::failure(std::move(marker).error());
    }
    payloads[7] = std::move(marker).value();
    return Result<Bundle>::success(std::move(bundle));
}

int sync_fd(int fd) noexcept {
    int code;
    do {
        code = ::fsync(fd);
    } while (code < 0 && errno == EINTR);
    return code;
}

// 在父目录下创建随机命名的临时目录，最多重试 8 次冲突
Result<std::string> create_temp(int parent, const std::string &version) {
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        std::array<unsigned char, 16> random{};
        std::size_t done = 0;
        while (done < random.size()) {
            const auto count = ::getrandom(random.data() + done, random.size() - done, 0);
            if (count < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return io_error<std::string>(errno, "writer.random");
            }
            if (count == 0) {
                return fail<std::string>("random source ended early", "writer.random");
            }
            done += static_cast<std::size_t>(count);
        }
        auto name = ".finch-" + version + "-";
        for (const auto byte : random) {
            name += hex_digits[byte >> 4U];
            name += hex_digits[byte & 15U];
        }
        name += ".tmp";
        int code;
        do {
            code = ::mkdirat(parent, name.c_str(), 0700);
        } while (code < 0 && errno == EINTR);
        if (code == 0) {
            return Result<std::string>::success(std::move(name));
        }
        if (errno != EEXIST) {
            return io_error<std::string>(errno, "writer.mkdir");
        }
    }
    return fail<std::string>("temporary directory name collided repeatedly", "writer.mkdir");
}

int open_retry(int directory, const char *name, int flags, mode_t mode) {
    int fd;
    do {
        fd = ::openat(directory, name, flags, mode);
    } while (fd < 0 && errno == EINTR);
    return fd;
}

// 新建文件、写满、fsync 并关闭
Result<void> write_file(
    int directory, const char *name, std::string_view bytes, std::string_view temp) {
    const int fd =
        open_retry(directory, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return io_error<void>(errno, "writer.open", temp);
    }
    Fd output{fd};
    std::size_t done = 0;
    while (done < bytes.size()) {
        const auto chunk = std::min(
            bytes.size() - done, static_cast<std::size_t>(std::numeric_limits<ssize_t>::max()));
        const auto count = ::write(output.value, bytes.data() + done, chunk);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count < 0) {
            return io_error<void>(errno, "writer.write", temp);
        }
        if (count == 0) {
            return io_error<void>(EIO, "writer.write", temp);
        }
        done += static_cast<std::size_t>(count);
    }
    if (sync_fd(output.value) < 0) {
        return io_error<void>(errno, "writer.sync", temp);
    }
    if (output.close_checked() < 0) {
        return io_error<void>(errno, "writer.close", temp);
    }
    return Result<void>::success();
}

// 文件必须是常规文件且大小恰为预期
Result<void> check_size(int fd, std::size_t expected, std::string_view temp) {
    struct stat info{};

    int code;
    do {
        code = ::fstat(fd, &info);
    } while (code < 0 && errno == EINTR);
    if (code < 0) {
        return io_error<void>(errno, "writer.stat", temp);
    }
    if (!S_ISREG(info.st_mode) || info.st_size < 0
        || static_cast<std::uint64_t>(info.st_size) != expected) {
        return io_error<void>(EIO, "writer.stat", temp);
    }
    return Result<void>::success();
}

// 重新只读打开并逐字节回读，与写入字节比较
Result<void> verify_file(
    int directory, const char *name, std::string_view bytes, std::string_view temp) {
    const int fd = open_retry(directory, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0);
    if (fd < 0) {
        return io_error<void>(errno, "writer.open", temp);
    }
    Fd input{fd};
    if (auto sized = check_size(input.value, bytes.size(), temp); !sized) {
        return sized;
    }
    std::array<char, 16384> buffer{};
    std::size_t done = 0;
    while (done < bytes.size()) {
        if (done > static_cast<std::size_t>(std::numeric_limits<off_t>::max())) {
            return fail<void>("read offset overflows off_t", "writer.read");
        }
        const auto count = ::pread(input.value,
            buffer.data(),
            std::min(buffer.size(), bytes.size() - done),
            static_cast<off_t>(done));
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count < 0) {
            return io_error<void>(errno, "writer.read", temp);
        }
        const auto amount = static_cast<std::size_t>(count);
        if (count == 0 || std::memcmp(buffer.data(), bytes.data() + done, amount) != 0) {
            return io_error<void>(EIO, "writer.read", temp);
        }
        done += amount;
    }
    if (auto stable = check_size(input.value, bytes.size(), temp); !stable) {
        return stable;
    }
    if (input.close_checked() < 0) {
        return io_error<void>(errno, "writer.close", temp);
    }
    return Result<void>::success();
}

Result<void> write_verified_file(
    int directory, const char *name, std::string_view bytes, std::string_view temp) {
    if (auto written = write_file(directory, name, bytes, temp); !written) {
        return written;
    }
    return verify_file(directory, name, bytes, temp);
}

Result<void> exact_directory(int directory, std::string_view temp) {
    const auto result = detail::check_exact_directory(directory);
    if (result.check == detail::DirectoryCheck::ok) {
        return Result<void>::success();
    }
    return io_error<void>(result.error, "writer.directory", temp);
}

} // namespace

base::Result<PublishedSnapshot> write_snapshot(const std::string &parent_path,
    const std::vector<finch::document::Document> &documents,
    const finch::index::WeightedIndex &search,
    const finch::index::RecommendationDictionary &recommendation,
    const SnapshotMetadata &metadata,
    const SnapshotWriteLimits &limits) {
    static_assert(finch::document::record_format_version == artifact_layout[0].version);
    static_assert(finch::document::offset_table_version == artifact_layout[1].version);
    static_assert(finch::index::weight_serialization_version == artifact_layout[3].version);
    static_assert(finch::index::weight_policy_version == 1);
    static_assert(std::is_nothrow_move_constructible_v<Result<PublishedSnapshot>>);

    // 1. 预算与父路径检查
    if (!positive_limits(limits)) {
        return fail<PublishedSnapshot>(
            "all snapshot write budgets must be positive", "writer.limits");
    }
    auto components = path_components(parent_path);
    if (!components) {
        return Result<PublishedSnapshot>::failure(std::move(components).error());
    }

    // 2. 先在内存中编码并校验全部八个文件
    auto bundle = encode(documents, search, recommendation, metadata, limits);
    if (!bundle) {
        return Result<PublishedSnapshot>::failure(std::move(bundle).error());
    }

    // 3. 打开父目录，确认正式版本目录不存在
    const auto version = finch::base::decimal(metadata.snapshot.value());
    auto opened_parent = open_parent(parent_path.front() == '/', components.value());
    if (!opened_parent) {
        return Result<PublishedSnapshot>::failure(std::move(opened_parent).error());
    }
    Fd parent = std::move(opened_parent).value();

    struct stat existing{};

    int code;
    do {
        code = ::fstatat(parent.value, version.c_str(), &existing, AT_SYMLINK_NOFOLLOW);
    } while (code < 0 && errno == EINTR);
    if (code == 0) {
        return fail<PublishedSnapshot>(
            "official version directory already exists; refusing to overwrite", "writer.exists");
    }
    if (errno != ENOENT) {
        return io_error<PublishedSnapshot>(errno, "writer.stat");
    }

    // 4. 创建临时目录
    auto created = create_temp(parent.value, version);
    if (!created) {
        return Result<PublishedSnapshot>::failure(std::move(created).error());
    }
    const auto &temp = created.value();
    int fd;
    do {
        fd = ::openat(
            parent.value, temp.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return io_error<PublishedSnapshot>(errno, "writer.open", temp);
    }
    Fd directory{fd};

    // 5. 依次写入八个文件，每个都回读校验
    for (std::size_t i = 0; i < file_names.size(); ++i) {
        auto saved =
            write_verified_file(directory.value, file_names[i], bundle.value().bytes[i], temp);
        if (!saved) {
            return Result<PublishedSnapshot>::failure(std::move(saved).error());
        }
    }

    // 6. 确认目录恰为八个普通文件，并同步目录
    auto exact = exact_directory(directory.value, temp);
    if (!exact) {
        return Result<PublishedSnapshot>::failure(std::move(exact).error());
    }
    if (sync_fd(directory.value) < 0) {
        return io_error<PublishedSnapshot>(errno, "writer.sync", temp);
    }
    if (directory.close_checked() < 0) {
        return io_error<PublishedSnapshot>(errno, "writer.close", temp);
    }

    // 7. 原子发布：renameat2 是唯一提交点
    auto published = Result<PublishedSnapshot>::success(
        PublishedSnapshot{std::move(bundle.value().manifest), PublicationDurability::synced, 0});
    if (::renameat2(parent.value, temp.c_str(), parent.value, version.c_str(), RENAME_NOREPLACE)
        < 0) {
        return io_error<PublishedSnapshot>(errno, "writer.rename", temp);
    }

    // 8. 同步父目录；失败时已发布，只把持久性标为未确认
    if (sync_fd(parent.value) < 0) {
        published.value().durability = PublicationDurability::unconfirmed;
        published.value().system_errno = errno;
    }
    if (parent.close_checked() < 0 && published.value().system_errno == 0) {
        published.value().durability = PublicationDurability::unconfirmed;
        published.value().system_errno = errno;
    }
    return published;
}

} // namespace finch::snapshot
