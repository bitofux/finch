/*
 * PROJECT : FINCH
 * FILE    : flat_json.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 严格平面JSON配置解析实现 
 */

#include <finch/config/flat_json.hpp>

#include <set>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include <finch/io/file_read.hpp>

namespace finch::config {

namespace {

using Json = nlohmann::json;
constexpr std::uint64_t max_config_bytes = 65536;

} // namespace

base::Result<FlatObject> parse_flat_object(std::string_view text) {
    using Output = base::Result<FlatObject>;
    std::set<std::string> keys;
    bool structure_bad = false;
    try {
        // 1. 解析阶段拒绝所有数组和非根对象，并在键回调中检查重复键
        auto parsed = Json::parse(text.begin(),
            text.end(),
            [&keys, &structure_bad](int depth, Json::parse_event_t event, Json &value) {
                if (event == Json::parse_event_t::array_start
                    || (event == Json::parse_event_t::object_start && depth != 0)) {
                    structure_bad = true;
                }
                if (event == Json::parse_event_t::key
                    && !keys.insert(value.get<std::string>()).second) {
                    structure_bad = true;
                }
                return true;
            });
        if (structure_bad) {
            return Output::failure({"配置只允许扁平对象和标量值", "config.json"});
        }
        if (!parsed.is_object()) {
            return Output::failure({"配置根必须为对象", "config.json"});
        }

        // 2. 逐字段转换为 Finch 自有值类型
        FlatObject out;
        for (auto it = parsed.begin(); it != parsed.end(); ++it) {
            const auto &value = it.value();
            if (value.is_boolean()) {
                out.emplace(it.key(), value.get<bool>());
            } else if (value.is_string()) {
                auto text_value = value.get<std::string>();
                if (text_value.find('\0') != std::string::npos) {
                    return Output::failure({"配置字符串不能包含 NUL", "config.value"});
                }
                out.emplace(it.key(), std::move(text_value));
            } else if (value.is_number_unsigned()) {
                out.emplace(it.key(), value.get<std::uint64_t>());
            } else {
                return Output::failure({"配置字段类型非法：" + it.key(), "config.value"});
            }
        }
        return Output::success(std::move(out));
    } catch (const Json::exception &) {
        return Output::failure({"非法 JSON 或 UTF-8", "config.json"});
    }
}

base::Result<FlatObject> read_flat_object(std::string_view path) {
    using Output = base::Result<FlatObject>;
    // 1. 安全读取普通文件
    auto bytes = io::read_file_limited(path, max_config_bytes);
    if (!bytes) {
        return Output::failure({"配置文件无法读取：" + bytes.error().message, "config.file"});
    }
    if (bytes.value().empty()) {
        return Output::failure({"配置文件不能为空", "config.file"});
    }
    // 2. 交给严格解析
    return parse_flat_object(bytes.value());
}

} // namespace finch::config
