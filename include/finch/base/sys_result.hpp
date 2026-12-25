/*
 * PROJECT : FINCH
 * FILE    : sys_result.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 系统调用结果：成功值或者errno错误码
 */

#ifndef SYS_RESULT_HPP
#define SYS_RESULT_HPP

#include <system_error>
#include <variant>

namespace finch::base {

/**
 * 系统调用层结果：成功值或 errno 错误码。
 */
template <typename T>
using SysResult = std::variant<T, std::error_code>;

/** 将 errno 转为 generic_category 错误码。 */
inline std::error_code errno_code(int value) noexcept {
    return {value, std::generic_category()};
}

} // namespace finch::base

#endif // SYS_RESULT_HPP
