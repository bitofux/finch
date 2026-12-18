/*
 * PROJECT : FINCH
 * FILE    : test_result.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-16
 * BRIEF   : 测试Result 
 */
#include "support/check.hpp"

#include <string>
#include <variant>

#include <finch/base/result.hpp>

using finch::base::Error;
using finch::base::Result;

int main() {
    // 1. 成功分支：持有载荷，value可取
    {
        auto ok = Result<std::string>::success("hello");
        CHECK(ok);
        CHECK(ok.has_value());
        CHECK(ok.value() == "hello");
    }

    // 2. 失败分支：持有诊断，value抛出，不暴露半成品
    {
        auto bad = Result<std::string>::failure({"bad input", "demo.context"});
        CHECK(!bad);
        CHECK(bad.error().context == "demo.context");
        CHECK(bad.error().message == "bad input");

        bool threw = false;
        try {
            static_cast<void>(bad.value());
        } catch (const std::bad_variant_access &) {
            threw = true;
        }
        CHECK(threw);
    }

    // 3. 成功分支上取error同样抛出
    {
        auto ok = Result<int>::success(7);
        bool threw = false;
        try {
            static_cast<void>(ok.error());
        } catch (const std::bad_variant_access &) {
            threw = true;
        }
        CHECK(threw);
    }

    // 4. 右值取出后拥有独立存储
    {
        std::string owned = Result<std::string>::success("owned").value();
        CHECK(owned == "owned");

        Error error = Result<int>::failure({"m", "c"}).error();
        CHECK(error.message == "m" && error.context == "c");
    }

    // 5. void特化
    {
        auto ok = Result<void>::success();
        CHECK(ok);
        ok.value();

        auto bad = Result<void>::failure({"nope", "void.context"});
        CHECK(!bad);
        CHECK(bad.error().context == "void.context");

        bool threw = false;
        try {
            bad.value();
        } catch (const std::bad_variant_access &) {
            threw = true;
        }
        CHECK(threw);
    }

    std::cout << "ok\n";
    return 0;
}
