/*
 * PROJECT : FINCH
 * FILE    : connection_identify.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 连接路由身份与身份表实现 
 */

#include <finch/base/connection_identity.hpp>

#include <limits>
#include <stdexcept>

namespace finch::base {
namespace {

// 校验槽容量范围
std::size_t checked_slots(std::size_t slots) {
    if (slots == 0 || slots > 65536) {
        throw std::invalid_argument("invalid identity table capacity");
    }
    return slots;
}

} // namespace

ConnectionIdentityTable::ConnectionIdentityTable(std::uint32_t reactor_id, std::size_t slots)
    : reactor_id_(reactor_id), entries_(checked_slots(slots)) {}

std::variant<ConnectionRegistration, IdentityError> ConnectionIdentityTable::activate(
    std::size_t slot_index) noexcept {
    if (slot_index >= entries_.size()) {
        return IdentityError::invalid_slot;
    }
    auto &entry = entries_[slot_index];
    if (entry.token != 0) {
        return IdentityError::already_live;
    }
    if (entry.generation == std::numeric_limits<std::uint64_t>::max()) {
        return IdentityError::generation_exhausted;
    }
    if (next_token_ == 0) {
        return IdentityError::token_exhausted;
    }
    // 所有拒绝都在提交之前；提交后只写预分配槽和纯值
    ++entry.generation;
    entry.token = next_token_;
    next_token_ = next_token_ == std::numeric_limits<std::uint64_t>::max() ? 0 : next_token_ + 1;
    return ConnectionRegistration{
        {reactor_id_, static_cast<std::uint32_t>(slot_index), entry.generation}, entry.token};
}

bool ConnectionIdentityTable::matches(ConnectionId identity) const noexcept {
    return identity.valid() && identity.reactor_id == reactor_id_
           && identity.slot_index < entries_.size() && entries_[identity.slot_index].token != 0
           && entries_[identity.slot_index].generation == identity.generation;
}

bool ConnectionIdentityTable::retire(ConnectionId identity) noexcept {
    if (!matches(identity)) {
        return false;
    }
    entries_[identity.slot_index].token = 0;
    return true;
}

std::optional<ConnectionId> ConnectionIdentityTable::lookup(
    std::uint64_t poll_token) const noexcept {
    if (poll_token == 0) {
        return std::nullopt;
    }
    for (std::size_t slot = 0; slot < entries_.size(); ++slot) {
        if (entries_[slot].token == poll_token) {
            return ConnectionId{
                reactor_id_, static_cast<std::uint32_t>(slot), entries_[slot].generation};
        }
    }
    return std::nullopt;
}

} // namespace finch::base
