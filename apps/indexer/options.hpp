/*
 * PROJECT : FINCH
 * FILE    : options.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : finch-indexer命令行选项
 */

#ifndef OPTIONS_HPP
#define OPTIONS_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace finch::indexer {

/**
 * finch-indexer 的全部选项。
 */
struct Options final {
    std::string output;                 // 快照发布父目录
    std::uint64_t version = 0;          // 快照版本号
    std::string build_version;          // 构建身份名
    std::string input;                  // 语料目录
    std::string tokenizer = "english";  // english 或 cppjieba
    std::vector<std::string> stopwords; // 停用词文件，可重复
    std::string dictionary;             // cppjieba 主词典
    std::string model;                  // cppjieba HMM 模型
    std::string user_dictionary;        // cppjieba 用户词典
    bool hmm = true;                    // cppjieba HMM 开关
    std::uint32_t dedup_distance = 3;   // SimHash 汉明距离阈值
    std::string base_url;               // 文档托管前缀（必需）；所有文档 url 为前缀加相对路径
};

/**
 * 静态帮助文本。
 */
const char *usage() noexcept;

/**
 * 解析并校验命令行参数；非法参数返回失败。
 */
struct ParseResult {
    bool ok = false;   // 是否解析成功
    bool help = false; // 是否请求帮助
    Options options;   // 解析出的选项
    std::string error; // 失败原因
};

ParseResult parse_arguments(int argc, char **argv);

} // namespace finch::indexer

#endif // OPTIONS_HPP
