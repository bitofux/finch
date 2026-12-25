/*
 * PROJECT : FINCH
 * FILE    : path_open.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 逐段O_NOFOLLOW路径打开 
 */

#ifndef PATH_OPEN_HPP
#define PATH_OPEN_HPP

#include <string>
#include <string_view>

#include <finch/io/unique_fd.hpp>

namespace finch::io {

/**
 * 逐组件打开路径，全程 O_NOFOLLOW，拒绝 ".."；
 * 绝对路径从 "/"、相对路径从 "." 开始。
 * last_flags 是最后组件附加的打开标志，中间组件固定 O_DIRECTORY | O_RDONLY。
 * 空路径、含 NUL、以 "/" 结尾、无文件名或含 ".." 返回 EINVAL，其余为系统 errno。
 */
[[nodiscard]] base::SysResult<UniqueFd> open_path_nofollow(std::string_view path, int last_flags);

/**
 * 父目录描述符加最后一个组件名，用于创建尚不存在的文件。
 */
struct ParentAndName final {
    UniqueFd directory; // 已打开的父目录
    std::string name;   // 最后一个路径组件名
};

/**
 * 逐组件打开路径的父目录，不打开最后一个组件；
 * path 校验失败返回 EINVAL，其余为系统 errno。
 */
[[nodiscard]] base::SysResult<ParentAndName> open_parent_nofollow(std::string_view path);

} // namespace finch::io

#endif // PATH_OPEN_HPP
