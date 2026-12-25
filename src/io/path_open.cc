/*
 * PROJECT : FINCH
 * FILE    : path_open.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 逐段O_NOFOLLOW路径打开实现 
 */

#include <finch/io/path_open.hpp>

#include <cerrno>
#include <fcntl.h>
#include <string>
#include <utility>

#include <finch/base/sys_result.hpp>

namespace finch::io {

namespace {

// openat 被 EINTR 打断时重试
int open_component(int directory, const std::string &name, int flags) {
    int fd;
    do {
        fd = ::openat(directory, name.c_str(), flags);
    } while (fd < 0 && errno == EINTR);
    return fd;
}

} // namespace

base::SysResult<UniqueFd> open_path_nofollow(std::string_view input, int last_flags) {
    const std::string path(input);
    if (path.empty() || path.find('\0') != path.npos || path.back() == '/') {
        return base::errno_code(EINVAL);
    }
    // 1. 打开起始目录
    int root;
    do {
        root = ::open(path.front() == '/' ? "/" : ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    } while (root < 0 && errno == EINTR);
    if (root < 0) {
        return base::errno_code(errno);
    }
    UniqueFd current(root);
    UniqueFd file;

    // 2. 逐组件打开，中间只能进入目录
    std::size_t begin = path.front() == '/' ? 1 : 0;
    while (begin < path.size()) {
        const auto end = path.find('/', begin);
        const bool last = end == path.npos;
        const auto part = path.substr(begin, last ? path.size() - begin : end - begin);
        if (part == "..") {
            return base::errno_code(EINVAL);
        }
        if (!part.empty() && part != ".") {
            const int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | (last ? last_flags : O_DIRECTORY);
            const int next = open_component(current.get(), part, flags);
            if (next < 0) {
                return base::errno_code(errno);
            }
            if (last) {
                file = UniqueFd(next);
            } else {
                current = UniqueFd(next);
            }
        }
        if (last) {
            break;
        }
        begin = end + 1;
    }
    if (!file) {
        return base::errno_code(EINVAL); // 如 "." 或 "a/." 没有文件名
    }
    return file;
}

base::SysResult<ParentAndName> open_parent_nofollow(std::string_view input) {
    const std::string path(input);
    if (path.empty() || path.find('\0') != path.npos || path.back() == '/') {
        return base::errno_code(EINVAL);
    }
    // 1. 打开起始目录
    int root;
    do {
        root = ::open(path.front() == '/' ? "/" : ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    } while (root < 0 && errno == EINTR);
    if (root < 0) {
        return base::errno_code(errno);
    }
    UniqueFd directory(root);

    // 2. 依次进入父目录组件，最后一段留给调用方
    std::size_t begin = path.front() == '/' ? 1 : 0;
    for (;;) {
        const auto end = path.find('/', begin);
        const auto part = path.substr(begin, end == path.npos ? end : end - begin);
        if (part == "..") {
            return base::errno_code(EINVAL);
        }
        if (end == path.npos) {
            if (part.empty() || part == ".") {
                return base::errno_code(EINVAL);
            }
            return ParentAndName{std::move(directory), part};
        }
        if (!part.empty() && part != ".") {
            const int next = open_component(
                directory.get(), part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (next < 0) {
                return base::errno_code(errno);
            }
            directory = UniqueFd(next);
        }
        begin = end + 1;
    }
}

} // namespace finch::io
