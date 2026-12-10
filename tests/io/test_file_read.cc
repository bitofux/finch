/*
 * PROJECT : FINCH
 * FILE    : test_file_read.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-10
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <finch/io/file_read.hpp>
#include <optional>

int main() {
    // 1. 可读到真实文件
    {
        auto result = finch::io::read_file("tests/data/en/txt/rfc40.txt");
        CHECK(result.has_value());
        CHECK(result->size() == 3825);
    }

    // 2. 中文TXT文件
    {
        auto result = finch::io::read_file("tests/data/zh/txt/ab.1.txt");
        CHECK(result.has_value());
        CHECK((*result).size());
    }

    // 3. 文件不存在，返回nullopt
    {
        auto result = finch::io::read_file("tests/data/not_exist.txt");
        CHECK(!result.has_value());
    }

    std::cout << "ok\n";
    return 0;
}
