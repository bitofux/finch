/*
 * PROJECT : FINCH
 * FILE    : business_request.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : SEARCH/SUGGEST业务请求解析实现 
 */
#include <finch/service/business_request.hpp>

#include <set>
#include <string>

#include <nlohmann/json.hpp>

namespace finch::service {
namespace {

// 解析为JSON对象；根层重复键或根不是对象时返回nullopt
std::optional<nlohmann::json> parse_object(const std::string &body) {
    std::set<std::string> keys;
    bool duplicate = false;
    // 回调只观察根对象（depth==1）的键，重复则记下，不中断解析
    const auto callback =
        [&](int depth, nlohmann::json::parse_event_t event, nlohmann::json &value) {
            if (event == nlohmann::json::parse_event_t::key && depth == 1) {
                if (!keys.insert(value.get<std::string>()).second) {
                    duplicate = true;
                }
            }
            return true;
        };
    try {
        auto json = nlohmann::json::parse(body, callback);
        if (duplicate || !json.is_object()) {
            return std::nullopt;
        }
        return json;
    } catch (const nlohmann::json::parse_error &) {
        return std::nullopt;
    }
}

// 字段存在时必须是无符号整数；不存在保持原值。类型错误返回false
bool read_unsigned(const nlohmann::json &json, const char *name, std::uint64_t &value) {
    if (!json.contains(name)) {
        return true;
    }
    if (!json[name].is_number_unsigned()) {
        return false;
    }
    value = json[name].get<std::uint64_t>();
    return true;
}

// 读取SEARCH专有字段：mode、summary_window、summary_context
bool read_search_fields(const nlohmann::json &json, BusinessRequest &request) {
    if (json.contains("mode")) {
        if (!json["mode"].is_string()) {
            return false;
        }
        const auto mode = json["mode"].get<std::string>();
        if (mode != "and" && mode != "or") {
            return false;
        }
        request.mode = mode == "and" ? query::QueryMode::all : query::QueryMode::any;
    }
    if (!read_unsigned(json, "summary_window", request.summary_window)
        || !read_unsigned(json, "summary_context", request.summary_context)) {
        return false;
    }
    return request.summary_window >= 1 && request.summary_window <= 4096
           && request.summary_context < request.summary_window;
}

// 读取SUGGEST专有字段：normalize_key
bool read_suggest_fields(const nlohmann::json &json, BusinessRequest &request) {
    if (!json.contains("normalize_key")) {
        return true;
    }
    if (!json["normalize_key"].is_boolean()) {
        return false;
    }
    request.normalize_key = json["normalize_key"].get<bool>();
    return true;
}

} // namespace

std::optional<BusinessRequest> parse_business_request(
    const protocol::Frame &request, std::uint64_t max_k) {
    BusinessRequest result;
    if (request.message_type == protocol::MessageType::search_request) {
        result.kind = RequestKind::search;
    } else if (request.message_type == protocol::MessageType::suggest_request) {
        result.kind = RequestKind::suggest;
    } else {
        return std::nullopt;
    }
    const bool search = result.kind == RequestKind::search;

    const auto json = parse_object(request.body);
    if (!json) {
        return std::nullopt;
    }

    // 1. 未知键：每个命令只允许自己的字段集合
    const std::set<std::string> allowed =
        search
            ? std::set<std::string>{"query", "mode", "top_k", "summary_window", "summary_context"}
            : std::set<std::string>{"key", "top_k", "normalize_key"};
    for (const auto &item : json->items()) {
        if (allowed.count(item.key()) == 0) {
            return std::nullopt;
        }
    }

    // 2. 必需的文本字段
    const char *text_name = search ? "query" : "key";
    if (!json->contains(text_name) || !(*json)[text_name].is_string()) {
        return std::nullopt;
    }
    result.text = (*json)[text_name].get<std::string>();

    // 3. 公共字段top_k，再读命令专有字段
    if (!read_unsigned(*json, "top_k", result.top_k) || result.top_k == 0 || result.top_k > max_k) {
        return std::nullopt;
    }
    const bool fields_ok =
        search ? read_search_fields(*json, result) : read_suggest_fields(*json, result);
    if (!fields_ok) {
        return std::nullopt;
    }
    return result;
}

} // namespace finch::service
