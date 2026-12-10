/*
 * PROJECT : FINCH
 * FILE    : test_document_id.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-09
 * BRIEF   : 
 */
#include "../support/check.hpp"

#include <cstdint>
#include <type_traits>

#include <finch/base/document_id.hpp>

using finch::base::DocumentId;

// 编译期检查：整数和DocumentId之间不能隐式转换，不满足就编译失败
static_assert(!std::is_convertible_v<std::uint64_t, DocumentId>);
static_assert(!std::is_convertible_v<DocumentId, std::uint64_t>);

int main() {
    CHECK(DocumentId{3} == DocumentId{3});
    CHECK(DocumentId{3} != DocumentId{4});
    CHECK(DocumentId{3} < DocumentId{4});
    CHECK(DocumentId{0}.value() == 0);

    std::cout << "ok\n";
    return 0;
}
