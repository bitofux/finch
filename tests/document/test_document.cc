/*
 * PROJECT : FINCH
 * FILE    : test_document.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-09
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <finch/document/document.hpp>

using finch::base::DocumentId;
using finch::document::Document;

int main() {
    Document doc = {DocumentId{3}, "a/b.txt", "b", "hello", std::nullopt};

    CHECK(doc.id_.value() == 3);
    CHECK(!doc.url_.has_value());

    std::cout << "ok\n";
    return 0;
}
