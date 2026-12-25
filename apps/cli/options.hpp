/*
 * PROJECT : FINCH
 * FILE    : options.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : finch-cli命令后选项
 */

#ifndef OPTIONS_HPP
#define OPTIONS_HPP

#include <cstdint>
#include <string>
#include <vector>

#include <finch/query/query.hpp>

namespace finch::cli {

/**
 * finch-cli 的全部选项。
 */
struct Options final {
    std::string command;       // SEARCH 或 SUGGEST
    std::string snapshot;      // 快照父目录
    std::uint64_t version = 0; // 快照版本号
    bool version_set = false;  // 是否提供 --version
    std::string input;         // --query 或 --key 的值
    bool input_set = false;    // 是否提供查询输入

    // 查询参数
    finch::query::QueryMode mode = finch::query::QueryMode::any; // AND 或 OR

    // 分词与资源
    std::string tokenizer = "english";  // english 或 cppjieba
    std::vector<std::string> stopwords; // 停用词文件，可重复
    std::string dictionary;             // cppjieba 主词典
    std::string model;                  // cppjieba HMM 模型
    std::string user_dictionary;        // cppjieba 用户词典
    bool hmm = true;                    // cppjieba HMM 开关

    // 返回条数
    std::uint64_t top_k = 10; // 请求返回条数

    // 摘要
    std::uint64_t summary_window = 160; // 摘要窗口标量数
    std::uint64_t summary_context = 40; // 摘要前文标量数

    // SUGGEST
    bool normalize_key = false; // 是否规范化词键
};

/**
 * 静态帮助文本。
 */
const char *usage() noexcept;

/**
 * 命令行解析结果。
 */
struct ParseResult {
    bool ok = false;   // 是否解析成功
    bool help = false; // 是否请求帮助
    Options options;   // 解析出的选项
    std::string error; // 失败原因
};

ParseResult parse_arguments(int argc, char **argv);

} // namespace finch::cli

#endif // OPTIONS_HPP
