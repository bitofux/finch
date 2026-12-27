/*
 * PROJECT : FINCH
 * FILE    : business_request.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : SEARCH/SUGGEST业务请求解析 
 */

#ifndef BUSINESS_REQUEST_HPP
#define BUSINESS_REQUEST_HPP

#include <cstdint>
#include <optional>
#include <string>

#include <finch/protocol/frame_decoder.hpp>
#include <finch/query/query.hpp>

namespace finch::service {

/**
 * 请求命令种类，由帧的消息类型决定。
 */
enum class RequestKind {
    search, // SEARCH，需要query字段
    suggest // SUGGEST，需要key字段
};

/**
 * 已通过严格schema校验的业务请求，全部字段为拥有的值。
 */
struct BusinessRequest final {
    RequestKind kind = RequestKind::search;        // 命令种类
    std::string text;                              // SEARCH的query或SUGGEST的key原文
    query::QueryMode mode = query::QueryMode::any; // 仅SEARCH：or对应any，and对应all
    std::uint64_t top_k = 10;                      // 返回条数，范围[1, max_k]
    std::uint64_t summary_window = 160;            // 仅SEARCH：摘要窗口标量数，范围[1, 4096]
    std::uint64_t summary_context = 40; // 仅SEARCH：命中前上下文标量数，范围[0, window-1]
    bool normalize_key = false;         // 仅SUGGEST：是否先规范化key
};

/**
 * 按严格schema解析SEARCH/SUGGEST请求Body。
 * 拒绝重复键、未知键、错误类型、非整数、越界取值；任何失败返回nullopt，对应INVALID_REQUEST。
 * 只接受search_request与suggest_request，其他消息类型也返回nullopt。
 */
[[nodiscard]] std::optional<BusinessRequest> parse_business_request(
    const protocol::Frame &request, std::uint64_t max_k);

} // namespace finch::service

#endif // BUSINESS_REQUEST_HPP
