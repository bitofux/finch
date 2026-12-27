/*
 * PROJECT : FINCH
 * FILE    : test_business_request.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <iostream>
#include <string>

#include <finch/service/business_request.hpp>

using namespace finch::protocol;
using namespace finch::service;
using finch::query::QueryMode;

namespace {

Frame search(const std::string &body) {
    return Frame{MessageType::search_request, 0, 1, body};
}

Frame suggest(const std::string &body) {
    return Frame{MessageType::suggest_request, 0, 1, body};
}

} // namespace

int main() {
    // 1. SEARCH 默认值与全字段
    {
        const auto r = parse_business_request(search(R"({"query":"中文 search"})"), 100);
        CHECK(r.has_value());
        CHECK(r->kind == RequestKind::search && r->text == "中文 search");
        CHECK(r->mode == QueryMode::any && r->top_k == 10);
        CHECK(r->summary_window == 160 && r->summary_context == 40);

        const auto full = parse_business_request(
            search(
                R"({"query":"a","mode":"and","top_k":5,"summary_window":50,"summary_context":0})"),
            100);
        CHECK(full.has_value());
        CHECK(full->mode == QueryMode::all && full->top_k == 5);
        CHECK(full->summary_window == 50 && full->summary_context == 0);
    }

    // 2. SUGGEST 默认值与全字段
    {
        const auto r = parse_business_request(suggest(R"({"key":"dict"})"), 100);
        CHECK(r.has_value());
        CHECK(r->kind == RequestKind::suggest && r->text == "dict");
        CHECK(!r->normalize_key && r->top_k == 10);

        const auto full = parse_business_request(
            suggest(R"({"key":"Dict","top_k":3,"normalize_key":true})"), 100);
        CHECK(full.has_value() && full->normalize_key && full->top_k == 3);
    }

    // 3. 拒绝：重复键、未知键、缺字段、错误类型
    CHECK(!parse_business_request(search(R"({"query":"a","query":"b"})"), 100));
    CHECK(!parse_business_request(search(R"({"query":"a","key":"b"})"), 100));
    CHECK(!parse_business_request(suggest(R"({"key":"a","query":"b"})"), 100));
    CHECK(!parse_business_request(search(R"({"top_k":3})"), 100));
    CHECK(!parse_business_request(search(R"({"query":1})"), 100));
    CHECK(!parse_business_request(search(R"({"query":"a","mode":"xor"})"), 100));
    CHECK(!parse_business_request(search(R"({"query":"a","mode":1})"), 100));
    CHECK(!parse_business_request(suggest(R"({"key":"a","normalize_key":"yes"})"), 100));

    // 4. 拒绝：整数类型与范围
    CHECK(!parse_business_request(search(R"({"query":"a","top_k":0})"), 100));
    CHECK(!parse_business_request(search(R"({"query":"a","top_k":101})"), 100));
    CHECK(parse_business_request(search(R"({"query":"a","top_k":100})"), 100).has_value());
    CHECK(!parse_business_request(search(R"({"query":"a","top_k":-1})"), 100));
    CHECK(!parse_business_request(search(R"({"query":"a","top_k":1.5})"), 100));
    CHECK(!parse_business_request(search(R"({"query":"a","top_k":"3"})"), 100));
    CHECK(!parse_business_request(search(R"({"query":"a","summary_window":0})"), 100));
    CHECK(!parse_business_request(search(R"({"query":"a","summary_window":4097})"), 100));
    CHECK(!parse_business_request(
        search(R"({"query":"a","summary_window":10,"summary_context":10})"), 100));

    // 5. 拒绝：根不是对象、语法错误、非SEARCH/SUGGEST类型
    CHECK(!parse_business_request(search(R"(["a"])"), 100));
    CHECK(!parse_business_request(search(R"({"query":)"), 100));
    CHECK(!parse_business_request(Frame{MessageType::ping, 0, 1, "{}"}, 100));

    std::cout << "ok\n";
    return 0;
}
