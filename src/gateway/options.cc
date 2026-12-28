/*
 * PROJECT : FINCH
 * FILE    : options.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : finch-gateway 命令行选项解析
 */

#include <finch/gateway/options.hpp>

#include <algorithm>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <set>

namespace finch::gateway {

namespace {

base::Result<GatewayOptions> fail(std::string message) {
    return base::Result<GatewayOptions>::failure(base::Error{std::move(message), "gateway.option"});
}

// 十进制无符号整数，须落在 [low, high]
bool number(const std::string &text, std::uint64_t low, std::uint64_t high, std::uint64_t &out) {
    if (text.empty() || text.size() > 18 ||
        !std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        return false;
    }
    out = std::stoull(text);
    return out >= low && out <= high;
}

// 解析数字 IP；loopback 返回是否回环
bool numeric_ip(const std::string &text, bool &loopback) {
    if (text.find('\0') != std::string::npos) return false;
    in_addr v4{};
    if (::inet_pton(AF_INET, text.c_str(), &v4) == 1) {
        loopback = (ntohl(v4.s_addr) >> 24) == 127;
        return true;
    }
    in6_addr v6{};
    if (::inet_pton(AF_INET6, text.c_str(), &v6) == 1) {
        loopback = IN6_IS_ADDR_LOOPBACK(&v6);
        return true;
    }
    return false;
}

} // namespace

base::Result<GatewayOptions> parse_gateway_options(const std::vector<std::string> &arguments) {
    GatewayOptions options;
    std::set<std::string> seen;
    for (std::size_t i = 0; i < arguments.size(); i += 2) {
        const auto &name = arguments[i];
        if (i + 1 >= arguments.size()) return fail("选项缺少值: " + name);
        const auto &value = arguments[i + 1];
        if (!seen.insert(name).second) return fail("选项重复: " + name);
        std::uint64_t n = 0;
        bool loopback = false;
        bool ok = true;
        if (name == "--backend-host") {
            ok = numeric_ip(value, loopback);
            options.config.backend_host = value;
        } else if (name == "--backend-port") {
            ok = number(value, 1, 65535, n);
            options.config.backend_port = static_cast<std::uint16_t>(n);
        } else if (name == "--listen-address") {
            ok = numeric_ip(value, loopback) && loopback;
            options.listen_address = value;
        } else if (name == "--port") {
            ok = number(value, 0, 65535, n);
            options.port = static_cast<std::uint16_t>(n);
        } else if (name == "--workers") {
            ok = number(value, 1, 64, n);
            options.workers = n;
        } else if (name == "--queue-capacity") {
            ok = number(value, 1, 1024, n);
            options.queue_capacity = n;
        } else if (name == "--read-timeout-ms") {
            ok = number(value, 1, 86400000, options.config.read_timeout_ms);
        } else if (name == "--backend-timeout-ms") {
            ok = number(value, 1, 86400000, options.config.backend_timeout_ms);
        } else if (name == "--write-timeout-ms") {
            ok = number(value, 1, 86400000, options.config.write_timeout_ms);
        } else if (name == "--log-file") {
            ok = !value.empty();
            options.log_file = value;
        } else {
            return fail("未知选项: " + name);
        }
        if (!ok) return fail("选项值非法: " + name);
    }
    if (options.config.backend_port == 0) return fail("--backend-port 是必需选项");
    return base::Result<GatewayOptions>::success(std::move(options));
}

} // namespace finch::gateway
