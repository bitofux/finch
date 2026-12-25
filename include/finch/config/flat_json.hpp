/*
 * PROJECT : FINCH
 * FILE    : flat_json.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 严格平面JSON配置解析 
 */

#ifndef FLAT_JSON_HPP
#define FLAT_JSON_HPP

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>

#include <finch/base/result.hpp>

namespace finch::config {

/** 配置字段值：布尔、非负整数或字符串。 */
using FlatValue = std::variant<bool, std::uint64_t, std::string>;

/** 平面配置对象；键按字节序稳定排列。 */
using FlatObject = std::map<std::string, FlatValue, std::less<>>;

/**
 * 严格解析平面 JSON 对象：根必须为对象，只允许上述三种值；
 * 拒绝重复键、嵌套对象、数组、null、负数、浮点数、注释和尾逗号。
 * 失败上下文：config.json 表示 JSON 语法或结构不合法，config.value 表示字段类型或内容不合法。
 */
[[nodiscard]] base::Result<FlatObject> parse_flat_object(std::string_view text);

/**
 * 读取至多 64KiB 的普通配置文件并解析；不跟随符号链接，拒绝空文件。
 * 失败上下文：config.file 或 config.json。
 */
[[nodiscard]] base::Result<FlatObject> read_flat_object(std::string_view path);

} // namespace finch::config

#endif // FLAT_JSON_HPP
