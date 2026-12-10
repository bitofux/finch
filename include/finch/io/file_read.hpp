/*
 * PROJECT : FINCH
 * FILE    : file_read.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-10
 * BRIEF   : 
 */

#ifndef FILE_READ_HPP
#define FILE_READ_HPP

#include <filesystem>
#include <optional>
#include <string>

namespace finch::io {

// 读取整个文件到字符串
// 失败(文件不存在、没有权限、读取中途出错)返回std::nullopt
std::optional<std::string> read_file(const std::filesystem::path &path);

} // namespace finch::io

#endif // FILE_READ_HPP
