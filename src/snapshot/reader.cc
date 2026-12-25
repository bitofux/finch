/*
 * PROJECT : FINCH
 * FILE    : reader.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 快照加载与原子发布 
 */

#include <finch/snapshot/reader.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

#include <finch/base/decimal.hpp>
#include <finch/document/record_format.hpp>
#include <finch/index/posting.hpp>
#include <finch/text/term_frequency.hpp>

#include "snapshot_files.hpp"

namespace finch::snapshot {
namespace {

using base::Result;
using View = std::string_view;
using detail::Fd;
constexpr const auto &names = detail::file_names;

template <typename T>
Result<T> fail(std::string context) {
    return Result<T>::failure(
        {"snapshot is incomplete, over budget, or inconsistent", std::move(context)});
}

template <typename T>
Result<T> io(std::string context, const char *system_message) {
    return Result<T>::failure({system_message, std::move(context)});
}

// 词表五项预算必须为正
bool lexicon_limits(const finch::index::LexiconLimits &v) noexcept {
    return v.max_input_terms && v.max_input_bytes && v.max_term_bytes && v.max_distinct_terms
           && v.max_vocabulary_bytes;
}

// 全部读取预算必须为正
bool positive(const SnapshotReadLimits &v) noexcept {
    const auto &d = v.documents;
    const auto &s = v.search;
    const auto &r = v.recommendation;
    return d.record.max_field_bytes && d.record.max_record_bytes && d.max_documents
           && d.max_library_bytes && d.max_table_bytes && v.manifest.max_manifest_bytes
           && v.manifest.max_file_bytes && v.manifest.max_total_file_bytes
           && lexicon_limits(s.lexicon) && s.max_documents && s.max_document_tokens
           && s.max_total_tokens && s.max_postings_per_term && lexicon_limits(r.lexicon)
           && r.max_documents && r.max_total_tokens && r.max_characters && r.max_character_links;
}

// 逐组件打开目录，不跟随符号链接，拒绝 .. 与 NUL
Result<Fd> open_directory(const std::string &path) {
    if (path.empty() || path.find('\0') != std::string::npos) {
        return fail<Fd>("reader.path");
    }
    std::vector<std::string> parts;
    for (std::size_t start = 0; start < path.size();) {
        auto end = path.find('/', start);
        auto part = path.substr(start, end == std::string::npos ? end : end - start);
        if (part == "..") {
            return fail<Fd>("reader.path");
        }
        if (!part.empty() && part != ".") {
            parts.push_back(std::move(part));
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }

    constexpr int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    int fd;
    do {
        fd = ::openat(AT_FDCWD, path.front() == '/' ? "/" : ".", flags, 0);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return io<Fd>("reader.open", std::strerror(errno));
    }
    Fd current{fd};
    for (const auto &part : parts) {
        do {
            fd = ::openat(current.value, part.c_str(), flags, 0);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            return io<Fd>("reader.open", std::strerror(errno));
        }
        Fd next{fd};
        if (current.close_checked() < 0) {
            return io<Fd>("reader.close", std::strerror(errno));
        }
        current.value = next.release();
    }
    return Result<Fd>::success(std::move(current));
}

// 目录必须恰好是八个普通文件
Result<void> exact_directory(int fd) {
    using detail::DirectoryCheck;
    const auto result = detail::check_exact_directory(fd);
    switch (result.check) {
        case DirectoryCheck::ok:
            return Result<void>::success();
        case DirectoryCheck::open:
            return io<void>("reader.open", std::strerror(result.error));
        case DirectoryCheck::directory:
            return io<void>("reader.directory", std::strerror(result.error));
        case DirectoryCheck::stat:
            return io<void>("reader.stat", std::strerror(result.error));
        case DirectoryCheck::close:
            return io<void>("reader.close", std::strerror(result.error));
        case DirectoryCheck::unexpected:
            break;
    }
    return fail<void>("reader.directory");
}

// 读取前后文件属性必须一致
bool unchanged(const struct stat &a, const struct stat &b) noexcept {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size
           && a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec
           && a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}

// 读取整个普通文件；read 前后核对 stat，防止读取期间被替换或改动
Result<std::string> read_file(int directory,
    const char *name,
    std::uint64_t limit,
    std::optional<std::uint64_t> expected = std::nullopt) {
    int fd;
    do {
        fd = ::openat(directory, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return io<std::string>("reader.open", std::strerror(errno));
    }
    Fd owner{fd};

    struct stat before{};
    struct stat after{};

    int r;
    do {
        r = ::fstat(fd, &before);
    } while (r < 0 && errno == EINTR);
    if (r < 0) {
        return io<std::string>("reader.stat", std::strerror(errno));
    }
    if (!S_ISREG(before.st_mode) || before.st_size < 0) {
        return fail<std::string>("reader.stat");
    }
    const auto size = static_cast<std::uint64_t>(before.st_size);
    if (size > limit || size > std::string{}.max_size() || (expected && size != *expected)) {
        return fail<std::string>("reader.bytes");
    }

    std::string bytes(static_cast<std::size_t>(size), '\0');
    std::size_t done = 0;
    while (done < bytes.size()) {
        const auto chunk = std::min<std::size_t>(bytes.size() - done, 32768);
        ssize_t got;
        do {
            got = ::pread(fd, bytes.data() + done, chunk, static_cast<off_t>(done));
        } while (got < 0 && errno == EINTR);
        if (got < 0) {
            return io<std::string>("reader.read", std::strerror(errno));
        }
        if (got == 0) {
            return fail<std::string>("reader.read");
        }
        done += static_cast<std::size_t>(got);
    }

    do {
        r = ::fstat(fd, &after);
    } while (r < 0 && errno == EINTR);
    if (r < 0) {
        return io<std::string>("reader.stat", std::strerror(errno));
    }
    if (!unchanged(before, after)) {
        return fail<std::string>("reader.stat");
    }
    if (owner.close_checked() < 0) {
        return io<std::string>("reader.close", std::strerror(errno));
    }
    return Result<std::string>::success(std::move(bytes));
}

// 逐行读取：每次返回一行，去掉末尾换行；没有换行则失败
struct Lines final {
    View rest; // 还没读的字节

    bool next(View &out) noexcept {
        const auto end = rest.find('\n');
        if (end == View::npos) {
            return false;
        }
        out = rest.substr(0, end);
        rest.remove_prefix(end + 1);
        return true;
    }
};

// 按单个空格拆字段；不允许空字段、行首行尾空格或连续空格
struct Tokens final {
    View rest;        // 还没拆的字节
    bool good = true; // 是否仍符合规范

    bool next(View &out) noexcept {
        if (rest.empty()) {
            return false;
        }
        const auto end = rest.find(' ');
        if (end == 0) {
            good = false;
            rest = {};
            return false;
        }
        out = rest.substr(0, end);
        if (end == View::npos) {
            rest = {};
        } else {
            rest.remove_prefix(end + 1);
            if (rest.empty()) {
                good = false;
            }
        }
        return true;
    }
};

// 把一行拆成恰好 N 个字段
template <std::size_t N>
bool split(View line, std::array<View, N> &out) noexcept {
    Tokens tokens{line};
    for (auto &field : out) {
        if (!tokens.next(field)) {
            return false;
        }
    }
    View extra;
    return !tokens.next(extra) && tokens.good;
}

// 单个小写 hex 数字的值；非法返回 -1
int nibble(char c) noexcept {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// 16 位小写 hex 表示的 binary64
bool floating(View value) noexcept {
    return value.size() == 16 && std::all_of(value.begin(), value.end(), [](char c) {
        return nibble(c) >= 0;
    });
}

// 把偶数长度的小写 hex 解码为字节串
Result<std::string> word(View hex, std::uint64_t limit) {
    if (hex.empty() || hex.size() % 2 || hex.size() / 2 > limit) {
        return fail<std::string>("reader.syntax");
    }
    std::string out;
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int hi = nibble(hex[i]);
        const int lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            return fail<std::string>("reader.syntax");
        }
        out.push_back(static_cast<char>(static_cast<unsigned char>((hi << 4) | lo)));
    }
    return Result<std::string>::success(std::move(out));
}

// 解析 search-lexicon.txt
Result<std::vector<std::string>> parse_lexicon(
    View bytes, const Manifest &manifest, const SnapshotReadLimits &limits) {
    Lines lines{bytes};
    View line;
    std::array<View, 2> summary{};
    std::uint64_t count = 0;
    if (!lines.next(line) || line != "FINCH-LEXICON 1") {
        return fail<std::vector<std::string>>("reader.version");
    }
    if (!lines.next(line) || !split(line, summary) || summary[0] != "S"
        || !finch::base::parse_decimal(summary[1], count) || count != manifest.search.terms
        || count > limits.search.lexicon.max_distinct_terms || count > bytes.size() / 7) {
        return fail<std::vector<std::string>>("reader.syntax");
    }
    std::vector<std::string> terms;
    for (std::uint64_t t = 0; t < count; ++t) {
        std::array<View, 3> f{};
        std::uint64_t id = 0;
        if (!lines.next(line) || !split(line, f) || f[0] != "T"
            || !finch::base::parse_decimal(f[1], id) || id != t) {
            return fail<std::vector<std::string>>("reader.syntax");
        }
        auto key = word(f[2], limits.search.lexicon.max_term_bytes);
        if (!key) {
            return Result<std::vector<std::string>>::failure(std::move(key).error());
        }
        terms.push_back(std::move(key).value());
    }
    if (!lines.rest.empty()) {
        return fail<std::vector<std::string>>("reader.syntax");
    }
    return Result<std::vector<std::string>>::success(std::move(terms));
}

// 解析 offsets.bin 和 documents.bin，重建按 DocumentId 升序的文档列表
Result<std::vector<finch::document::Document>> parse_documents(
    const std::array<std::string, 6> &bytes, const Manifest &m, const SnapshotReadLimits &limits) {
    // 1. 解码偏移表
    auto table = finch::document::decode_offset_table(bytes[1], limits.documents);
    if (!table) {
        return Result<std::vector<finch::document::Document>>::failure(std::move(table).error());
    }
    if (table.value().library_bytes != bytes[0].size()
        || table.value().entries.size() != m.search.documents) {
        return fail<std::vector<finch::document::Document>>("reader.semantic");
    }

    // 2. 按表项切出每条记录，解码并核对身份
    std::vector<finch::document::Document> out;
    out.reserve(table.value().entries.size());
    for (const auto &entry : table.value().entries) {
        View slice{bytes[0].data() + static_cast<std::size_t>(entry.offset),
            static_cast<std::size_t>(entry.length)};
        auto valid = finch::document::validate_record(slice, limits.documents.record);
        if (!valid) {
            return Result<std::vector<finch::document::Document>>::failure(
                std::move(valid).error());
        }
        if (valid.value().doc_id != entry.doc_id) {
            return fail<std::vector<finch::document::Document>>("reader.semantic");
        }
        auto decoded = finch::document::decode_record(slice, limits.documents.record);
        if (!decoded) {
            return Result<std::vector<finch::document::Document>>::failure(
                std::move(decoded).error());
        }
        out.push_back(std::move(decoded).value());
    }
    return Result<std::vector<finch::document::Document>>::success(std::move(out));
}

using Weighted = Result<finch::index::WeightedIndex>;

// 读取权重文件 S 行：文档数、总 token、总关系数必须与清单一致
bool read_search_header(Lines &lines,
    const std::vector<finch::document::Document> &records,
    const Manifest &m,
    std::uint64_t &postings) {
    View line;
    std::array<View, 4> summary{};
    std::uint64_t n = 0;
    std::uint64_t total = 0;
    return lines.next(line) && split(line, summary) && summary[0] == "S"
           && finch::base::parse_decimal(summary[1], n)
           && finch::base::parse_decimal(summary[2], total)
           && finch::base::parse_decimal(summary[3], postings) && n == records.size()
           && total == m.search.total_tokens && postings == m.search.postings;
}

// 读取 D 行，逐篇对应文档记录：D id tokens distinct norm
bool read_search_documents(Lines &lines,
    const std::vector<finch::document::Document> &records,
    std::size_t term_count,
    std::vector<finch::index::IndexDocument> &input) {
    View line;
    for (const auto &record : records) {
        std::array<View, 5> f{};
        std::uint64_t id = 0;
        std::uint64_t tokens = 0;
        std::uint64_t distinct = 0;
        if (!lines.next(line) || !split(line, f) || f[0] != "D"
            || !finch::base::parse_decimal(f[1], id) || id != record.id_.value()
            || !finch::base::parse_decimal(f[2], tokens)
            || !finch::base::parse_decimal(f[3], distinct) || distinct > term_count
            || !floating(f[4])) {
            return false;
        }
        input.push_back({record.id_, {{}, tokens}});
    }
    return true;
}

// 读取一个词的 T 行及其后 df 条 P 行；posting 按文档递增并回填到各文档 TF
Result<void> read_search_term(Lines &lines,
    std::size_t t,
    const std::vector<std::string> &terms,
    std::uint64_t doc_count,
    std::uint64_t postings,
    std::uint64_t &seen,
    std::vector<finch::index::IndexDocument> &input,
    const SnapshotReadLimits &limits) {
    View line;
    std::array<View, 5> f{};
    std::uint64_t id = 0;
    std::uint64_t df = 0;
    if (!lines.next(line) || !split(line, f) || f[0] != "T" || !finch::base::parse_decimal(f[1], id)
        || id != t || !finch::base::parse_decimal(f[3], df) || df == 0 || df > doc_count
        || df > limits.search.max_postings_per_term || !floating(f[4])) {
        return fail<void>("reader.syntax");
    }
    auto key = word(f[2], limits.search.lexicon.max_term_bytes);
    if (!key) {
        return Result<void>::failure(std::move(key).error());
    }
    if (key.value() != terms[t]) {
        return fail<void>("reader.semantic");
    }

    std::uint64_t previous = 0;
    for (std::uint64_t p = 0; p < df; ++p) {
        std::uint64_t term = 0;
        std::uint64_t doc = 0;
        std::uint64_t tf = 0;
        if (!lines.next(line) || !split(line, f) || f[0] != "P"
            || !finch::base::parse_decimal(f[1], term) || term != t
            || !finch::base::parse_decimal(f[2], doc) || (p && doc <= previous)
            || !finch::base::parse_decimal(f[3], tf) || tf == 0 || !floating(f[4])
            || seen >= postings) {
            return fail<void>("reader.syntax");
        }
        const auto doc_id = finch::base::DocumentId{doc};
        const auto it =
            std::lower_bound(input.begin(), input.end(), doc_id, [](const auto &entry, auto value) {
                return entry.document_id < value;
            });
        if (it == input.end() || it->document_id != doc_id
            || !it->frequencies.terms.emplace(terms[t], tf).second) {
            return fail<void>("reader.semantic");
        }
        previous = doc;
        ++seen;
    }
    return Result<void>::success();
}

// 解析 search-weights.txt 并重建 WeightedIndex，再规范重导出逐字节比较
Weighted parse_search(View bytes,
    const std::vector<std::string> &terms,
    const std::vector<finch::document::Document> &records,
    const Manifest &m,
    const SnapshotReadLimits &limits) {
    // 1. 文件头
    Lines lines{bytes};
    View line;
    std::uint64_t postings = 0;
    if (!lines.next(line) || line != "FINCH-WEIGHTS 1 1") {
        return fail<finch::index::WeightedIndex>("reader.version");
    }
    if (!read_search_header(lines, records, m, postings)) {
        return fail<finch::index::WeightedIndex>("reader.semantic");
    }

    // 2. 读取文档行
    std::vector<finch::index::IndexDocument> input;
    input.reserve(records.size());
    if (!read_search_documents(lines, records, terms.size(), input)) {
        return fail<finch::index::WeightedIndex>("reader.syntax");
    }

    // 3. 读取每个词的行和它的 Posting 行
    std::uint64_t seen = 0;
    for (std::size_t t = 0; t < terms.size(); ++t) {
        auto term =
            read_search_term(lines, t, terms, records.size(), postings, seen, input, limits);
        if (!term) {
            return Weighted::failure(std::move(term).error());
        }
    }
    if (!lines.rest.empty() || seen != postings) {
        return fail<finch::index::WeightedIndex>("reader.syntax");
    }

    // 4. 用 InvertedIndex 和 WeightedIndex 重建
    auto raw = finch::index::InvertedIndex::build(input, limits.search);
    if (!raw) {
        return Weighted::failure(std::move(raw).error());
    }
    input.clear(); // 原始索引已拥有倒排，释放临时 TF 表
    auto weighted = finch::index::WeightedIndex::build(std::move(raw).value(),
        {limits.search.max_documents,
            limits.search.lexicon.max_distinct_terms,
            limits.manifest.max_file_bytes});
    if (!weighted) {
        return weighted;
    }

    // 5. 规范重导出并与磁盘字节比较，确认权重、顺序和浮点位值完全一致
    auto canonical = weighted.value().serialize({limits.manifest.max_file_bytes});
    if (!canonical) {
        return Weighted::failure(std::move(canonical).error());
    }
    if (canonical.value() != bytes) {
        return fail<finch::index::WeightedIndex>("reader.semantic");
    }
    return weighted;
}

// 解析推荐词典与字符索引
Result<finch::index::RecommendationDictionary> parse_recommendation(
    View bytes, View characters, const Manifest &m, const SnapshotReadLimits &limits) {
    // 1. 推荐词典文件头与 S 行
    Lines lines{bytes};
    View line;
    std::array<View, 4> f{};
    std::uint64_t docs = 0;
    std::uint64_t total = 0;
    std::uint64_t count = 0;
    if (!lines.next(line) || line != "FINCH-RECOMMENDATION 1") {
        return fail<finch::index::RecommendationDictionary>("reader.version");
    }
    if (!lines.next(line) || !split(line, f) || f[0] != "S"
        || !finch::base::parse_decimal(f[1], docs) || !finch::base::parse_decimal(f[2], total)
        || !finch::base::parse_decimal(f[3], count) || docs != m.recommendation.documents
        || total != m.recommendation.total_tokens || count != m.recommendation.terms
        || count > limits.recommendation.lexicon.max_distinct_terms || count > bytes.size() / 9) {
        return fail<finch::index::RecommendationDictionary>("reader.semantic");
    }

    // 2. 逐行读取词和累计次数
    finch::text::RecommendationFrequencies input{{}, total, docs};
    std::string previous;
    for (std::uint64_t t = 0; t < count; ++t) {
        std::uint64_t id = 0;
        std::uint64_t frequency = 0;
        if (!lines.next(line) || !split(line, f) || f[0] != "T"
            || !finch::base::parse_decimal(f[1], id) || id != t
            || !finch::base::parse_decimal(f[3], frequency) || frequency == 0) {
            return fail<finch::index::RecommendationDictionary>("reader.syntax");
        }
        auto key = word(f[2], limits.recommendation.lexicon.max_term_bytes);
        if (!key) {
            return Result<finch::index::RecommendationDictionary>::failure(std::move(key).error());
        }
        if (t && key.value() <= previous) {
            return fail<finch::index::RecommendationDictionary>("reader.semantic");
        }
        previous = key.value();
        input.terms.emplace(std::move(key).value(), frequency);
    }
    if (!lines.rest.empty()) {
        return fail<finch::index::RecommendationDictionary>("reader.syntax");
    }

    // 3. 构建推荐词典
    auto dictionary = finch::index::RecommendationDictionary::build(input, limits.recommendation);
    if (!dictionary) {
        return dictionary;
    }
    input.terms.clear(); // 词典已拥有词键与频次

    // 4. 字符索引文件头与 S 行
    Lines rows{characters};
    std::array<View, 3> s{};
    std::uint64_t scalars = 0;
    std::uint64_t links = 0;
    if (!rows.next(line) || line != "FINCH-CHARACTERS 1") {
        return fail<finch::index::RecommendationDictionary>("reader.version");
    }
    if (!rows.next(line) || !split(line, s) || s[0] != "S"
        || !finch::base::parse_decimal(s[1], scalars) || !finch::base::parse_decimal(s[2], links)
        || scalars != dictionary.value().characters().size()
        || scalars != m.recommendation.characters || links != m.recommendation.character_links) {
        return fail<finch::index::RecommendationDictionary>("reader.semantic");
    }

    // 5. 逐字符核对列表与重建出的字符索引逐项一致
    std::uint64_t seen = 0;
    for (const auto &[scalar, ids] : dictionary.value().characters()) {
        if (!rows.next(line)) {
            return fail<finch::index::RecommendationDictionary>("reader.syntax");
        }
        Tokens tokens{line};
        View token;
        std::uint64_t value = 0;
        if (!tokens.next(token) || token != "C" || !tokens.next(token)
            || !finch::base::parse_decimal(token, value)
            || value != static_cast<std::uint32_t>(scalar)) {
            return fail<finch::index::RecommendationDictionary>("reader.semantic");
        }
        for (const auto id : ids) {
            if (!tokens.next(token) || !finch::base::parse_decimal(token, value)
                || value != id.value() || seen >= links) {
                return fail<finch::index::RecommendationDictionary>("reader.semantic");
            }
            ++seen;
        }
        if (tokens.next(token) || !tokens.good) {
            return fail<finch::index::RecommendationDictionary>("reader.syntax");
        }
    }
    if (!rows.rest.empty() || seen != links) {
        return fail<finch::index::RecommendationDictionary>("reader.semantic");
    }
    return dictionary;
}

// 清单统计必须在各部件预算内
bool metadata_budgets(const Manifest &m, const SnapshotReadLimits &limits) noexcept {
    return m.search.documents
               <= std::min(limits.documents.max_documents, limits.search.max_documents)
           && m.files[0].bytes <= limits.documents.max_library_bytes
           && m.files[1].bytes <= limits.documents.max_table_bytes
           && m.search.terms <= limits.search.lexicon.max_distinct_terms
           && m.search.total_tokens <= limits.search.max_total_tokens
           && m.recommendation.documents <= limits.recommendation.max_documents
           && m.recommendation.terms <= limits.recommendation.lexicon.max_distinct_terms
           && m.recommendation.total_tokens <= limits.recommendation.max_total_tokens
           && m.recommendation.characters <= limits.recommendation.max_characters
           && m.recommendation.character_links <= limits.recommendation.max_character_links;
}

} // namespace

// SnapshotReader 的唯一状态
struct SnapshotReader::State final {
    Manifest manifest;                                     // 完整清单
    finch::index::WeightedIndex search;                    // 搜索部件
    finch::index::RecommendationDictionary recommendation; // 推荐部件
    std::vector<finch::document::Document> documents;      // 按 ID 升序的文档
};

SnapshotReader::SnapshotReader(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {}

SnapshotReader::SnapshotReader(SnapshotReader &&other) noexcept = default;

SnapshotReader &SnapshotReader::operator=(SnapshotReader &&other) noexcept {
    if (this != &other) {
        state_ = std::move(other.state_);
    }
    return *this;
}

SnapshotReader::~SnapshotReader() = default;

const Manifest *SnapshotReader::manifest() const & noexcept {
    return state_ ? &state_->manifest : nullptr;
}

const finch::index::WeightedIndex *SnapshotReader::search() const & noexcept {
    return state_ ? &state_->search : nullptr;
}

const finch::index::RecommendationDictionary *SnapshotReader::recommendation() const & noexcept {
    return state_ ? &state_->recommendation : nullptr;
}

const std::vector<finch::document::Document> *SnapshotReader::documents() const & noexcept {
    return state_ ? &state_->documents : nullptr;
}

const finch::document::Document *SnapshotReader::document(
    finch::base::DocumentId id) const & noexcept {
    if (!state_) {
        return nullptr;
    }
    const auto &values = state_->documents;
    const auto it =
        std::lower_bound(values.begin(), values.end(), id, [](const auto &entry, auto key) {
            return entry.id_ < key;
        });
    return it != values.end() && it->id_ == id ? &*it : nullptr;
}

base::Result<SnapshotReader> SnapshotReader::open(const std::string &parent_path,
    finch::base::SnapshotVersion expected_version,
    const SnapshotReadLimits &limits) {
    // 1. 全部预算必须为正
    if (!positive(limits)) {
        return fail<SnapshotReader>("reader.limits");
    }

    // 2. 打开父目录和版本目录，确认恰为八个普通文件
    auto parent = open_directory(parent_path);
    if (!parent) {
        return Result<SnapshotReader>::failure(std::move(parent).error());
    }
    const auto leaf = finch::base::decimal(expected_version.value());
    int fd;
    do {
        fd = ::openat(
            parent.value().value, leaf.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return io<SnapshotReader>("reader.open", std::strerror(errno));
    }
    Fd directory{fd};
    auto exact = exact_directory(fd);
    if (!exact) {
        return Result<SnapshotReader>::failure(std::move(exact).error());
    }

    // 3. 读取并解析 manifest，核对版本与预算
    auto manifest_bytes = read_file(fd, "manifest.txt", limits.manifest.max_manifest_bytes);
    if (!manifest_bytes) {
        return Result<SnapshotReader>::failure(std::move(manifest_bytes).error());
    }
    auto manifest = parse_manifest(manifest_bytes.value(), limits.manifest);
    if (!manifest) {
        return Result<SnapshotReader>::failure(std::move(manifest).error());
    }
    if (manifest.value().snapshot != expected_version) {
        return fail<SnapshotReader>("reader.version");
    }
    if (!metadata_budgets(manifest.value(), limits)) {
        return fail<SnapshotReader>("reader.bytes");
    }

    // 4. 核对 COMPLETE
    auto marker = completion_marker(manifest_bytes.value(), limits.manifest);
    if (!marker) {
        return Result<SnapshotReader>::failure(std::move(marker).error());
    }
    auto complete = read_file(fd, "COMPLETE", marker.value().size(), marker.value().size());
    if (!complete) {
        return Result<SnapshotReader>::failure(std::move(complete).error());
    }
    if (complete.value() != marker.value()) {
        return fail<SnapshotReader>("manifest.completion");
    }

    // 5. 按固定角色读取六个 payload，各核对尺寸与 SHA-256
    std::array<std::string, 6> payloads;
    for (std::size_t i = 0; i < payloads.size(); ++i) {
        auto bytes = read_file(
            fd, names[i], limits.manifest.max_file_bytes, manifest.value().files[i].bytes);
        if (!bytes) {
            return Result<SnapshotReader>::failure(std::move(bytes).error());
        }
        auto verified = verify_artifact(
            manifest.value(), static_cast<Artifact>(i), bytes.value(), limits.manifest);
        if (!verified) {
            return Result<SnapshotReader>::failure(std::move(verified).error());
        }
        payloads[i] = std::move(bytes).value();
    }

    // 6. 解码文档库与偏移表
    auto documents = parse_documents(payloads, manifest.value(), limits);
    if (!documents) {
        return Result<SnapshotReader>::failure(std::move(documents).error());
    }
    std::string{}.swap(payloads[0]);
    std::string{}.swap(payloads[1]);

    // 7. 解析搜索词表与权重并重建 WeightedIndex
    auto terms = parse_lexicon(payloads[2], manifest.value(), limits);
    if (!terms) {
        return Result<SnapshotReader>::failure(std::move(terms).error());
    }
    std::string{}.swap(payloads[2]);
    auto search =
        parse_search(payloads[3], terms.value(), documents.value(), manifest.value(), limits);
    if (!search) {
        return Result<SnapshotReader>::failure(std::move(search).error());
    }
    std::string{}.swap(payloads[3]);
    terms.value().clear();

    // 8. 解析推荐词典与字符索引
    auto rec = parse_recommendation(payloads[4], payloads[5], manifest.value(), limits);
    if (!rec) {
        return Result<SnapshotReader>::failure(std::move(rec).error());
    }
    std::string{}.swap(payloads[4]);
    std::string{}.swap(payloads[5]);

    // 9. 再次核对目录并关闭所有 fd
    auto final_directory = exact_directory(fd);
    if (!final_directory) {
        return Result<SnapshotReader>::failure(std::move(final_directory).error());
    }
    if (directory.close_checked() < 0 || parent.value().close_checked() < 0) {
        return io<SnapshotReader>("reader.close", std::strerror(errno));
    }

    // 10. 全部校验通过后再创建唯一拥有状态
    auto state = std::unique_ptr<State>{new State{std::move(manifest).value(),
        std::move(search).value(),
        std::move(rec).value(),
        std::move(documents).value()}};
    return Result<SnapshotReader>::success(SnapshotReader{std::move(state)});
}

} // namespace finch::snapshot
