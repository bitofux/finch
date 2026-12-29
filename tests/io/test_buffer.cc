/*
 * PROJECT : FINCH
 * FILE    : test_buffer.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <string>
#include <string_view>

#include <finch/io/buffer.hpp>

using finch::io::Buffer;

int main() {
    // 1. 初始容量上限校验
    {
        bool threw = false;
        try {
            Buffer bad(8, 9);
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        CHECK(threw);
    }

    // 2. 追加、查看、消费
    {
        Buffer buffer(16);
        CHECK(buffer.max_bytes() == 16);
        CHECK(buffer.readable_bytes() == 0);
        CHECK(buffer.append("hello"));
        CHECK(buffer.readable_view() == "hello");
        CHECK(buffer.consume(2));
        CHECK(buffer.readable_view() == "llo");
        CHECK(buffer.consume(3));
        CHECK(buffer.readable_bytes() == 0);
        CHECK(buffer.readable_view().empty());
        CHECK(!buffer.consume(1));
    }

    // 3. 超限拒绝且内容不变
    {
        Buffer buffer(5);
        CHECK(buffer.append("abc"));
        CHECK(!buffer.append("def"));
        CHECK(buffer.readable_view() == "abc");
        CHECK(buffer.append("de"));
        CHECK(buffer.readable_view() == "abcde");
    }

    // 4. 压缩后再追加；输入来自自身可读区
    {
        Buffer buffer(8, 8);
        CHECK(buffer.append("abcd"));
        CHECK(buffer.consume(2));
        CHECK(buffer.readable_view() == "cd");
        const auto view = buffer.readable_view();
        CHECK(buffer.append(view)); // 输入是自身内部内存
        CHECK(buffer.readable_view() == "cdcd");
    }

    // 5. 增长并保持内容
    {
        Buffer buffer(8192);
        std::string expected;
        for (int i = 0; i < 500; ++i) {
            const auto piece = std::string(10, static_cast<char>('a' + i % 26));
            CHECK(buffer.append(piece));
            expected += piece;
        }
        CHECK(buffer.readable_view() == expected);
        CHECK(buffer.capacity() >= expected.size());
    }

    // 从未分配存储的 Buffer 追加空串（UBSan 下检查不把空指针交给 memmove）
    {
        Buffer buffer(16);
        CHECK(buffer.append(""));
        CHECK(buffer.readable_bytes() == 0 && buffer.capacity() == 0);
        CHECK(buffer.append("ab") && buffer.append("") && buffer.readable_view() == "ab");
    }

    std::cout << "ok\n";
    return 0;
}
