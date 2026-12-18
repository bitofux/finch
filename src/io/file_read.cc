/*
 * PROJECT : FINCH
 * FILE    : file_read.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-10
 * BRIEF   : 
 */

#include <finch/io/file_read.hpp>

#include <algorithm>
#include <fcntl.h>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <ios>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <fstream>
#include <ios>
#include <iterator>
#include <optional>
#include <string>

namespace finch::io {

namespace {

struct FileDescriptor {
    int fd = -1;

    FileDescriptor() = default;

    explicit FileDescriptor(int value) noexcept : fd(value) {}

    FileDescriptor(const FileDescriptor &) = delete;
    FileDescriptor &operator=(const FileDescriptor &) = delete;

    ~FileDescriptor() {
        if (fd >= 0) {
            static_cast<void>(::close(fd));
        }
    }

    // 关闭当前描述符并接管新的描述符
    void reset(int value) noexcept {
        if (fd >= 0) {
            static_cast<void>(::close(fd));
        }
        fd = value;
    }
};

// 打开被EINTR打断时重试
int open_retry(int directory, const char *name, int flags) {
    int fd;
    do {
        fd = ::openat(directory, name, flags);
    } while (fd < 0 && errno == EINTR);
    return fd;
}

// 判断读取前后是否为同一个未变化的文件
bool same_file(const struct stat &a, const struct stat &b) noexcept {
    return a.st_size == b.st_size && a.st_ino == b.st_ino && a.st_dev == b.st_dev
           && a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec
           && a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}

} // namespace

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

base::Result<std::string> read_file_limited(std::string_view path, std::uint64_t limit) {
    auto failure = [](const char *context, std::string message) {
        return base::Result<std::string>::failure({std::move(message), context});
    };

    // 1. 路径基本检查
    if (path.empty() || path.find('\0') != path.npos || path.back() == '/') {
        return failure("io.path", "file path must be non-empty and not end with '/'");
    }

    // 2. 从根或当前目录开始逐段打开，不跟随符号链接
    FileDescriptor current(
        open_retry(AT_FDCWD, path.front() == '/' ? "/" : ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (current.fd < 0) {
        return failure("io.open", std::strerror(errno));
    }

    FileDescriptor file;
    std::size_t begin = path.front() == '/' ? 1 : 0;
    while (begin < path.size()) {
        auto end = path.find('/', begin);
        const bool last = end == path.npos;
        if (last) {
            end = path.size();
        }

        const auto part = path.substr(begin, end - begin);
        if (part.empty() || part == "." || part == "..") {
            return failure("io.path", "file path contains empty, '.' or '..' component");
        }

        const int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | (last ? O_NONBLOCK : O_DIRECTORY);
        const int next = open_retry(current.fd, std::string(part).c_str(), flags);
        if (next < 0) {
            return failure("io.open", std::strerror(errno));
        }

        if (last) {
            file.reset(next);
            break;
        }
        current.reset(next);
        begin = end + 1;
    }

    // 3. 只接受普通文件，读取前检查大小上限
    struct stat before{};
    struct stat after{};
    if (::fstat(file.fd, &before) != 0) {
        return failure("io.open", std::strerror(errno));
    }
    if (!S_ISREG(before.st_mode)) {
        return failure("io.file", "only regular files are accepted");
    }
    if (before.st_size < 0 || static_cast<std::uint64_t>(before.st_size) > limit) {
        return failure("io.bytes", "file exceeds byte limit");
    }

    // 4. 读完整个文件
    std::string bytes(static_cast<std::size_t>(before.st_size), '\0');
    std::size_t done = 0;
    while (done < bytes.size()) {
        const auto count =
            ::read(file.fd, bytes.data() + done, std::min<std::size_t>(65536, bytes.size() - done));
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count < 0) {
            return failure("io.open", std::strerror(errno));
        }
        if (count == 0) {
            return failure("io.changed", "unexpected end of file while reading");
        }
        done += static_cast<std::size_t>(count);
    }

    // 5. 确认没有额外字节，且文件在读取期间没有变化
    char extra = 0;
    ssize_t tail;
    do {
        tail = ::read(file.fd, &extra, 1);
    } while (tail < 0 && errno == EINTR);
    if (tail < 0) {
        return failure("io.open", std::strerror(errno));
    }
    if (::fstat(file.fd, &after) != 0) {
        return failure("io.open", std::strerror(errno));
    }
    if (tail != 0 || !same_file(before, after)) {
        return failure("io.changed", "file changed while reading");
    }
    if (::close(file.fd) != 0) {
        return failure("io.open", std::strerror(errno));
    }
    file.fd = -1;

    return base::Result<std::string>::success(std::move(bytes));
}
} // namespace finch::io
