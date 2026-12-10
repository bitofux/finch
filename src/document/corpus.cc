/*
 * PROJECT : FINCH
 * FILE    : corpus.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-10
 * BRIEF   : 
 */
#include "finch/base/document_id.hpp"
#include "finch/document/document.hpp"
#include <cstdint>
#include <finch/document/corpus.hpp>

#include <algorithm>
#include <filesystem>
#include <string>
#include <cctype>

#include <finch/document/txt_reader.hpp>
#include <finch/io/file_read.hpp>
#include <system_error>

namespace finch::document {
namespace {
// 将扩展名转换成小写，用于不区分大小写的判断文件类型
std::string lower_extension(const std::filesystem::path &p) {
    std::string ext = p.extension().string();

    for (auto &c : ext) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }

    return ext;
}

// 将绝对路径变成相对于root的逻辑来源名
std::string make_source(const std::filesystem::path &root, const std::filesystem::path &path) {
    return std::filesystem::relative(path, root).string();
}

} // namespace

ScanResult scan_corpus(const std::filesystem::path &root_path) {
    ScanResult result;

    // 定义标准库错误码
    std::error_code ec;

    // 存储收集到的正确文件路径(不包含目录、符号链接等等)
    std::vector<std::filesystem::path> files;

    for (auto it = std::filesystem::recursive_directory_iterator(root_path, ec);
        !ec && it != std::filesystem::recursive_directory_iterator{};
        it.increment(ec)) {
        // 判断it是否为普通文件(不是目录、符号链接、设备文件等)
        // ec有错误是true，无错误是false
        if (!it->is_regular_file(ec) || ec) {
            ec.clear();
            continue;
        }

        // 取得小写扩展名
        std::string ext = lower_extension(it->path());

        // 判断该扩展名是否是.txt、.html、.htm
        if (ext == ".txt" || ext == ".html" || ext == ".htm") {
            files.push_back(it->path());
        }
    }

    // 若ec有错误为true
    if (ec) {
        result.errors.push_back("无法遍历目录: " + root_path.string() + ec.message());
        return result;
    }

    // 对收集到的普通文件按照字节序排序
    std::sort(files.begin(), files.end(), [&](const auto &a, const auto &b) {
        return make_source(root_path, a) < make_source(root_path, b);
    });

    // 读取每个普通文件并将其输出对应一篇Docment
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto &path = files[i];

        // 生成文档id
        base::DocumentId id{static_cast<std::uint64_t>(i)};

        // 取当前普通文件的source
        std::string source = make_source(root_path, path);

        // 取文件原始字节
        auto bytes = io::read_file(path);
        if (!bytes.has_value()) {
            result.errors.push_back("无法读取 " + source);
            continue; // 失败跳过，不中断
        }

        // 取出扩展名
        std::string ext = lower_extension(path);

        // 若扩展名为.txt
        if (ext == ".txt") {
            // 将原始字节经过处理输出一篇Docment
            auto out = read_txt({id, source, std::move(*bytes), std::nullopt});
            if (!out.document) {
                result.errors.push_back("TXT 解析失败: " + source);
                continue; // 失败跳过，不中断
            }

            result.documents.push_back(std::move(*out.document));
        } else { // 若扩展名为.html
            result.documents.push_back(Document{id, source, source, "", std::nullopt});
        }
    }

    return result;
}
} // namespace finch::document
