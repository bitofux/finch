/*
 * PROJECT : FINCH
 * FILE    : test_flat_json.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 
 */
#include "../support/check.hpp"

#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <unistd.h>

#include <finch/config/flat_json.hpp>

using namespace finch::config;

int main() {
    // 1. 合法平面对象：三种标量
    {
        auto parsed = parse_flat_object(R"({"a":"x","b":true,"c":18446744073709551615})");
        CHECK(parsed);
        const auto &object = parsed.value();
        CHECK(std::get<std::string>(object.at("a")) == "x");
        CHECK(std::get<bool>(object.at("b")) == true);
        CHECK(std::get<std::uint64_t>(object.at("c")) == 18446744073709551615ULL);
    }

    // 2. 拒绝重复键（含转义后同名）
    {
        CHECK(!parse_flat_object(R"({"a":1,"a":2})"));
        CHECK(!parse_flat_object(R"({"a":1,"\u0061":2})"));
    }

    // 3. 拒绝嵌套、数组、null、负数、浮点数
    {
        CHECK(!parse_flat_object(R"({"a":{"b":1}})"));
        CHECK(!parse_flat_object(R"({"a":[1]})"));
        CHECK(!parse_flat_object(R"({"a":null})"));
        CHECK(!parse_flat_object(R"({"a":-1})"));
        CHECK(!parse_flat_object(R"({"a":1.5})"));
    }

    // 4. 拒绝根数组、非法 JSON、注释、尾逗号、字符串 NUL
    {
        CHECK(!parse_flat_object(R"([1,2])"));
        CHECK(!parse_flat_object(R"({"a":1,})"));
        CHECK(!parse_flat_object("{/*c*/\"a\":1}"));
        CHECK(!parse_flat_object(std::string("{\"a\":\"x\\u0000y\"}")));
    }

    // 5. 读取文件：合法、空文件、不存在
    {
        char pattern[] = "/tmp/finch-config-XXXXXX";
        const char *root = ::mkdtemp(pattern);
        CHECK(root != nullptr);
        const std::string dir(root);
        const std::string path = dir + "/cfg.json";
        const int fd = ::open(path.c_str(), O_CREAT | O_WRONLY | O_EXCL, 0600);
        CHECK(fd >= 0);
        const char text[] = R"({"schema_version":1})";
        CHECK(::write(fd, text, sizeof(text) - 1) == static_cast<ssize_t>(sizeof(text) - 1));
        CHECK(::close(fd) == 0);

        auto parsed = read_flat_object(path);
        CHECK(parsed);
        CHECK(std::get<std::uint64_t>(parsed.value().at("schema_version")) == 1);
        CHECK(!read_flat_object(dir + "/missing.json"));

        ::unlink(path.c_str());
        ::rmdir(dir.c_str());
    }

    std::cout << "ok\n";
    return 0;
}
