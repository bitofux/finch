/*
 * PROJECT : FINCH
 * FILE    : document.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-09
 * BRIEF   : 
 */

#ifndef DOCUMENT_HPP
#define DOCUMENT_HPP

#include <optional>
#include <string>

#include <finch/base/document_id.hpp>

namespace finch::document {
struct Document {
    base::DocumentId id_;
    std::string source_; // 相对语料根目录的路径，用'/'分隔
    std::string title_;
    std::string content_;            // 抽取后的纯文本
    std::optional<std::string> url_; // 没有链接时为nullopt
};
} // namespace finch::document

#endif // DOCUMENT_HPP
