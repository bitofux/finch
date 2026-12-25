/*
 * PROJECT : FINCH
 * FILE    : test_path_open.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 
 */
#include "../support/check.hpp"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include <finch/io/path_open.hpp>

int main() {
    char pattern[] = "/tmp/finch-path-open-XXXXXX";
    const char *root = ::mkdtemp(pattern);
    CHECK(root != nullptr);
    const std::string dir(root);
    const std::string file_path = dir + "/a.txt";

    // 准备普通文件与符号链接
    const int created = ::open(file_path.c_str(), O_CREAT | O_WRONLY | O_EXCL, 0600);
    CHECK(created >= 0);
    CHECK(::close(created) == 0);
    CHECK(::symlink("a.txt", (dir + "/link").c_str()) == 0);

    // 1. 正常打开普通文件
    {
        auto opened = finch::io::open_path_nofollow(file_path, O_RDONLY | O_NONBLOCK);
        CHECK(std::holds_alternative<finch::io::UniqueFd>(opened));
        struct stat info{};
        CHECK(::fstat(std::get<0>(opened).get(), &info) == 0);
        CHECK(S_ISREG(info.st_mode));
    }

    // 2. 拒绝符号链接
    {
        auto opened = finch::io::open_path_nofollow(dir + "/link", O_RDONLY | O_NONBLOCK);
        CHECK(std::holds_alternative<std::error_code>(opened));
        CHECK(std::get<1>(opened).value() == ELOOP);
    }

    // 3. 拒绝 ".."、尾部斜杠和空路径
    {
        CHECK(std::get<1>(finch::io::open_path_nofollow(dir + "/../a.txt", O_RDONLY)).value()
              == EINVAL);
        CHECK(std::get<1>(finch::io::open_path_nofollow(dir + "/a.txt/", O_RDONLY)).value()
              == EINVAL);
        CHECK(std::get<1>(finch::io::open_path_nofollow("", O_RDONLY)).value() == EINVAL);
    }

    // 4. 打开父目录并得到最后组件名
    {
        auto parent = finch::io::open_parent_nofollow(dir + "/new.log");
        CHECK(std::holds_alternative<finch::io::ParentAndName>(parent));
        CHECK(std::get<0>(parent).name == "new.log");
        struct stat info{};
        CHECK(::fstatat(std::get<0>(parent).directory.get(), "new.log", &info, 0) != 0);
        CHECK(errno == ENOENT);
    }

    ::unlink((dir + "/link").c_str());
    ::unlink(file_path.c_str());
    ::rmdir(dir.c_str());
    std::cout << "ok\n";
    return 0;
}
