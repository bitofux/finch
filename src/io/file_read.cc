/*
 * PROJECT : FINCH
 * FILE    : file_read.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-10
 * BRIEF   : 
 */

#include <finch/io/file_read.hpp>

#include <fstream>
#include <ios>
#include <iterator>
#include <optional>
#include <string>

namespace finch::io {
std::optional<std::string> read_file(const std::filesystem::path &path) {
    // 读文件
    std::ifstream in{path, std::ios::binary};

    // 打开文件失败返回std::nullopt
    if (!in) {
        return std::nullopt;
    }

    // 读取文件内容(使用string(首迭代器，尾迭代器)构造字符串，相当于把文件从头读到尾，装进字符串)
    std::string content{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};

    // 若读取过程中发生硬件级错误(比如磁盘损坏，或者读到一半文件被删除)
    if (in.bad()) {
        return std::nullopt;
    }

    // 触发NRVO，直接在返回处构造std::string对象
    return content;
}
} // namespace finch::io
