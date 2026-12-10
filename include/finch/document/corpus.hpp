/*
 * PROJECT : FINCH
 * FILE    : corpus.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-10
 * BRIEF   : 目录扫描器
 */

#ifndef CORPUS_HPP
#define CORPUS_HPP

#include <filesystem>
#include <string>
#include <vector>

#include <finch/document/document.hpp>

namespace finch::document {
struct ScanResult {
    std::vector<Document> documents; // 成功读取的全部文档，按来源名排序
    std::vector<std::string> errors; // 每个失败文件一条说明，不中断整体扫描
};

// 递归扫描root目录，处理.txt/.html/.htm，其他扩展忽略
// 按来源名(相对root的路径)排序后分配DocId，从0开始
ScanResult scan_corpus(const std::filesystem::path &root_path);
} // namespace finch::document

#endif // CORPUS_HPP
