/*
 * PROJECT : FINCH
 * FILE    : test_completion_identify.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 连接身份表测试 
 */

#include "../support/check.hpp"

#include <stdexcept>
#include <variant>

#include <finch/base/connection_identity.hpp>

using namespace finch::base;

int main() {
    // 1. 容量校验
    {
        bool threw = false;
        try {
            ConnectionIdentityTable table(0, 0);
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        CHECK(threw);
    }

    // 2. 激活、匹配、撤销与槽复用
    ConnectionIdentityTable table(0, 2);
    CHECK(table.capacity() == 2);

    auto first = table.activate(0);
    CHECK(std::holds_alternative<ConnectionRegistration>(first));
    const auto reg1 = std::get<ConnectionRegistration>(first);
    CHECK(reg1.identity.reactor_id == 0 && reg1.identity.slot_index == 0);
    CHECK(reg1.identity.generation == 1);
    CHECK(reg1.poll_token == 1);
    CHECK(table.matches(reg1.identity));
    CHECK(table.lookup(reg1.poll_token) == reg1.identity);
    CHECK(!table.lookup(0).has_value());

    CHECK(std::get<IdentityError>(table.activate(0)) == IdentityError::already_live);
    CHECK(std::get<IdentityError>(table.activate(2)) == IdentityError::invalid_slot);
    CHECK(!table.retire(ConnectionId{0, 1, 1}));
    CHECK(table.matches(reg1.identity));

    CHECK(table.retire(reg1.identity));
    CHECK(!table.matches(reg1.identity));
    CHECK(!table.lookup(reg1.poll_token).has_value());

    auto second = table.activate(0);
    CHECK(std::holds_alternative<ConnectionRegistration>(second));
    const auto reg2 = std::get<ConnectionRegistration>(second);
    CHECK(reg2.identity.generation == 2);
    CHECK(reg2.poll_token == 2);
    CHECK(table.matches(reg2.identity));
    CHECK(!table.matches(reg1.identity));
    CHECK(!table.retire(reg1.identity)); // 旧代次不能撤销新连接

    CHECK(!ConnectionId{}.valid());
    CHECK((ConnectionId{0, 0, 1}.valid()));
    CHECK((ConnectionId{0, 0, 1} == ConnectionId{0, 0, 1}));
    CHECK((ConnectionId{0, 0, 1} != ConnectionId{0, 0, 2}));

    std::cout << "ok\n";
    return 0;
}
