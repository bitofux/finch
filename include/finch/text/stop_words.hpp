/*
 * PROJECT : FINCH
 * FILE    : stop_words.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : 停用词集合 
 */

#ifndef STOP_WORDS_HPP
#define STOP_WORDS_HPP

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <finch/base/result.hpp>

namespace finch::text {

/**
 * 停用词解析的四项预算，均须为正数，等于上限合法。
 */
struct StopWordLimits final {
    std::uint64_t max_input_bytes = 0;      // 所有来源原字节总和，BOM、空行、重复项和CRLF都计入
    std::uint64_t max_entries = 0;          // 规范化后不重复的非空词条数
    std::uint64_t max_entry_bytes = 0;      // 任一规范化后词条的字节数，重复项也检查
    std::uint64_t max_vocabulary_bytes = 0; // 不重复词条的字节总和，不含容器开销
};

/**
 * 只读的停用词集合，拥有全部词条的存储。
 * 不读文件，不对待查词做规范化，匹配是精确的字节比较。
 */
class StopWords final {
public:
    /**
     * 合并多个字节来源，逐行规范化并一次性生成集合。
     * 每行必须规范化为单个词；空行和重复项被跳过；失败时不返回部分集合。
     */
    [[nodiscard]] static base::Result<StopWords> parse(
        const std::vector<std::string_view> &sources, const StopWordLimits &limits);

    /**
     * 精确字节查找，不对token做任何规范化。
     */
    [[nodiscard]] bool contains(std::string_view token) const;

    /**
     * 借用只读的词条集合，按UTF-8字节字典序排列。
     */
    [[nodiscard]] const std::set<std::string, std::less<>> &entries() const noexcept {
        return entries_;
    }

private:
    explicit StopWords(std::set<std::string, std::less<>> entries) : entries_(std::move(entries)) {}

    // 规范化后的唯一词条，std::less<>支持string_view直接查找
    std::set<std::string, std::less<>> entries_;
};
} // namespace finch::text

#endif // STOP_WORDS_HPP
