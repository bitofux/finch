/*
 * PROJECT : FINCH
 * FILE    : stop_words.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : 停用词集合 
 */

#include <finch/text/stop_words.hpp>

#include <string>
#include <utility>

#include <utf8.h>

#include <finch/text/normalize.hpp>

namespace finch::text {
namespace {

using StopSet = std::set<std::string, std::less<>>;

base::Result<void> problem(std::string context, std::string message) {
    return base::Result<void>::failure({std::move(message), std::move(context)});
}

// 校验一个来源是合法UTF-8且不含NUL，index是来源在参数中的序号，用于诊断
base::Result<void> check_encoding(std::string_view bytes, std::size_t index) {
    const auto invalid = utf8::find_invalid(bytes.begin(), bytes.end());
    if (invalid != bytes.end()) {
        return problem("stopwords.utf8",
            "source " + std::to_string(index) + " invalid UTF-8 at byte "
                + std::to_string(invalid - bytes.begin()));
    }

    const auto nul = bytes.find('\0');
    if (nul != bytes.npos) {
        return problem("stopwords.nul",
            "source " + std::to_string(index) + " NUL at byte " + std::to_string(nul));
    }

    return base::Result<void>::success();
}

/*
 * 处理一行：规范化后必须是单个词；空行和重复项跳过；新增词条受条数和字节预算约束。
 * vocabulary_bytes累计已接纳的不重复词条字节数。
 */
base::Result<void> add_entry(std::string_view line,
    const StopWordLimits &limits,
    StopSet &entries,
    std::uint64_t &vocabulary_bytes) {
    if (line.empty()) {
        return base::Result<void>::success();
    }

    // 规范化预算取这一行自身的大小，行内不会膨胀
    const auto size = static_cast<std::uint64_t>(line.size());
    auto normalized = normalize_utf8(line, {size, size});
    if (!normalized) {
        return base::Result<void>::failure(std::move(normalized).error());
    }

    auto entry = std::move(normalized).value();
    if (entry.empty()) {
        return base::Result<void>::success(); // 全空白行
    }

    // 规范化后仍含空格，说明一行里有多个词
    if (entry.find(' ') != entry.npos) {
        return problem("stopwords.entry", "one normalized entry per line required");
    }
    if (entry.size() > limits.max_entry_bytes) {
        return problem("stopwords.entry_bytes", "normalized entry exceeds byte budget");
    }

    // 重复项跳过，不计入条数和字节预算
    if (entries.find(entry) != entries.end()) {
        return base::Result<void>::success();
    }
    if (entries.size() == limits.max_entries) {
        return problem("stopwords.entries", "unique entry count exceeds budget");
    }
    if (entry.size() > limits.max_vocabulary_bytes - vocabulary_bytes) {
        return problem("stopwords.vocabulary_bytes", "unique entry bytes exceed budget");
    }

    vocabulary_bytes += entry.size();
    entries.insert(std::move(entry));
    return base::Result<void>::success();
}

} // namespace

base::Result<StopWords> StopWords::parse(
    const std::vector<std::string_view> &sources, const StopWordLimits &limits) {
    auto fail = [](std::string context, std::string message) {
        return base::Result<StopWords>::failure({std::move(message), std::move(context)});
    };

    // 1. 四项预算必须为正
    if (limits.max_input_bytes == 0 || limits.max_entries == 0 || limits.max_entry_bytes == 0
        || limits.max_vocabulary_bytes == 0) {
        return fail("stopwords.limits", "four positive configuration limits required");
    }

    // 2. 所有来源的原字节总和不超过预算，用减法比较避免溢出
    std::uint64_t input_bytes = 0;
    for (const auto source : sources) {
        if (source.size() > limits.max_input_bytes - input_bytes) {
            return fail("stopwords.input_bytes", "source bytes exceed budget");
        }
        input_bytes += source.size();
    }

    // 3. 每个来源都必须是合法UTF-8且不含NUL
    for (std::size_t i = 0; i < sources.size(); ++i) {
        auto valid = check_encoding(sources[i], i);
        if (!valid) {
            return base::Result<StopWords>::failure(std::move(valid).error());
        }
    }

    // 4. 逐来源逐行解析
    StopSet entries;
    std::uint64_t vocabulary_bytes = 0;
    for (auto source : sources) {
        // 去掉来源开头的UTF-8 BOM
        if (source.substr(0, 3) == "\xef\xbb\xbf") {
            source.remove_prefix(3);
        }

        for (std::size_t begin = 0; begin < source.size();) {
            auto end = source.find('\n', begin);
            if (end == source.npos) {
                end = source.size();
            }
            const auto line = source.substr(begin, end - begin);
            begin = end + 1;

            auto added = add_entry(line, limits, entries, vocabulary_bytes);
            if (!added) {
                return base::Result<StopWords>::failure(std::move(added).error());
            }
        }
    }

    return base::Result<StopWords>::success(StopWords(std::move(entries)));
}

bool StopWords::contains(std::string_view token) const {
    return entries_.find(token) != entries_.end();
}
} // namespace finch::text
