/*
 * PROJECT : FINCH
 * FILE    : txt_reader.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-10
 * BRIEF   : 
 */

#ifndef TXT_READER_HPP
#define TXT_READER_HPP

#include <optional>
#include <string>

#include <finch/document/document.hpp>

namespace finch::document {
struct TxtDocumentInput {
    base::DocumentId id;
    std::string source;               // 逻辑来源名(相对路径)
    std::string bytes;                // 文件原始字节
    std::optional<std::string> title; // 调用方提供的标题，可不给
};

struct TxtDocumentOutput {
    std::optional<Document> document; // 非法时为nullopt
    bool title_from_filename = false; // 标题回退成了文件名
};

// 纯函数：同样的输入永远得到同样的输出，不碰磁盘，不持有外部状态
TxtDocumentOutput read_txt(const TxtDocumentInput &input);
}; // namespace finch::document

#endif // TXT_READER_HPP
