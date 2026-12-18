/*
 * PROJECT : FINCH
 * FILE    : file_read.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-10
 * BRIEF   : 
 */

#ifndef FILE_READ_HPP
#define FILE_READ_HPP

#include <cstdint>
#include <string_view>
#include <filesystem>
#include <optional>
#include <string>

#include <finch/base/result.hpp>

namespace finch::io {

// 读取整个文件到字符串
// 失败(文件不存在、没有权限、读取中途出错)返回std::nullopt
std::optional<std::string> read_file(const std::filesystem::path &path);

/**
 * 读取普通文件的全部字节：不跟随符号链接，拒绝非普通文件，读取前检查字节上限，
 * 并核对读取期间文件未发生变化。
 * 失败context：io.path路径非法、io.open系统错误、io.file非普通文件、
 * io.bytes超限、io.changed读取期间变化或提前结束。
 */
[[nodiscard]] base::Result<std::string> read_file_limited(
    std::string_view path, std::uint64_t limit);

} // namespace finch::io

#endif // FILE_READ_HPP
