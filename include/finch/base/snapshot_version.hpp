/*
 * PROJECT : FINCH
 * FILE    : snapshot_version.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 快照版本号类型
 */

#ifndef SNAPSHOT_VERSION_HPP
#define SNAPSHOT_VERSION_HPP

#include <cstdint>

namespace finch::base {

/**
 * 快照的不透明版本号，用于目录名和 manifest；不代表时间先后，不比较大小。
 */
class SnapshotVersion {
public:
    explicit constexpr SnapshotVersion(std::uint64_t value) noexcept : value_{value} {}

    constexpr std::uint64_t value() const noexcept {
        return value_;
    }

    friend constexpr bool operator==(SnapshotVersion a, SnapshotVersion b) noexcept {
        return a.value_ == b.value_;
    }

    friend constexpr bool operator!=(SnapshotVersion a, SnapshotVersion b) noexcept {
        return a.value_ != b.value_;
    }

private:
    std::uint64_t value_;
};

} // namespace finch::base

#endif // SNAPSHOT_VERSION_HPP
