/*
 * PROJECT : FINCH
 * FILE    : snapshot_files.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 快照目录内部工具 
 */

#ifndef SNAPSHOT_FILES_HPP
#define SNAPSHOT_FILES_HPP

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace finch::snapshot::detail {

inline constexpr std::array<const char *, 8> file_names{{"documents.bin",
    "offsets.bin",
    "search-lexicon.txt",
    "search-weights.txt",
    "recommendation-dictionary.txt",
    "recommendation-characters.txt",
    "manifest.txt",
    "COMPLETE"}};

// 文件描述符RAII；析构时关闭
struct Fd final {
    int value;

    explicit Fd(int fd) noexcept : value(fd) {}

    Fd(const Fd &) = delete;
    Fd &operator=(const Fd &) = delete;

    Fd(Fd &&other) noexcept : value(std::exchange(other.value, -1)) {}

    ~Fd() {
        if (value >= 0) {
            (void)::close(value);
        }
    }

    // 关闭并清空；close失败也不重试，因为fd可能已被复用
    int close_checked() noexcept {
        const int fd = std::exchange(value, -1);
        return fd < 0 ? 0 : ::close(fd);
    }

    // 放弃所有权并返回裸fd
    int release() noexcept {
        return std::exchange(value, -1);
    }
};

// 目录流RAII
struct Directory final {
    DIR *value;

    ~Directory() {
        if (value) {
            (void)::closedir(value);
        }
    }
};

// 目录核对的结果类别
enum class DirectoryCheck {
    ok,
    open,
    directory,
    stat,
    unexpected,
    close
};

struct DirectoryResult {
    DirectoryCheck check = DirectoryCheck::ok; // 核对结果
    int error = 0;                             // 系统错误号
};

// 目录里必须恰好是八个预期的常规文件：无多余项、无重复、无符号链接或子目录
inline DirectoryResult check_exact_directory(int directory) {
    int copy;
    do {
        copy = ::openat(directory, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
    } while (copy < 0 && errno == EINTR);
    if (copy < 0) {
        return {DirectoryCheck::open, errno};
    }

    Fd owner{copy};
    DIR *raw = ::fdopendir(copy);
    if (!raw) {
        return {DirectoryCheck::directory, errno};
    }
    (void)owner.release(); // fdopendir成功接管复制fd
    Directory stream{raw};

    std::array<bool, 8> found{};
    for (;;) {
        errno = 0;
        const auto *entry = ::readdir(raw);
        if (!entry) {
            if (errno) {
                return {DirectoryCheck::directory, errno};
            }
            break;
        }
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        const auto name =
            std::find_if(file_names.begin(), file_names.end(), [&](const char *expected) {
                return std::strcmp(entry->d_name, expected) == 0;
            });
        if (name == file_names.end()) {
            return {DirectoryCheck::unexpected, EINVAL};
        }
        const auto slot = static_cast<std::size_t>(name - file_names.begin());

        struct stat info{};

        int code;
        do {
            code = ::fstatat(directory, entry->d_name, &info, AT_SYMLINK_NOFOLLOW);
        } while (code < 0 && errno == EINTR);
        if (code < 0) {
            return {DirectoryCheck::stat, errno};
        }
        if (found[slot] || !S_ISREG(info.st_mode)) {
            return {DirectoryCheck::unexpected, EINVAL};
        }
        found[slot] = true;
    }
    if (!std::all_of(found.begin(), found.end(), [](bool v) {
            return v;
        })) {
        return {DirectoryCheck::unexpected, EINVAL};
    }
    stream.value = nullptr;
    if (::closedir(raw) < 0) {
        return {DirectoryCheck::close, errno};
    }
    return {};
}

} // namespace finch::snapshot::detail

#endif // SNAPSHOT_FILES_HPP
