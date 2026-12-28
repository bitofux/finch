/*
 * PROJECT : FINCH
 * FILE    : server_settings.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 服务启动配置加载
 */

#ifndef SERVER_SETTINGS_HPP
#define SERVER_SETTINGS_HPP

#include <cstdint>
#include <string>
#include <vector>

#include <finch/base/result.hpp>
#include <finch/observability/log_settings.hpp>
#include <finch/server/online_server.hpp>
#include <finch/service/search_service.hpp>

namespace finch::server {

/**
 * 完整拥有服务启动配置；监听地址不与自身字符串视图绑定。
 * 默认值由 load_server_settings 按当前硬件和既有组件默认值建立。
 */
struct ServerSettings final {
    observability::LogSettings log;        // 日志级别、目标与轮转；默认 info 到 stderr
    service::SearchServiceConfig service;  // 快照路径、版本、分词资源与查询预算
    OnlineServerConfig server;             // 监听、连接、任务、结果与 Reactor 预算
    std::string listen_address = "127.0.0.1"; // 数值 IPv4/IPv6，地址族由冒号推导
    std::uint64_t run_ms = 0;              // [0,86400000]；0 等待停止信号
    std::int64_t shutdown_ms = 1000;       // [0,86400000] 网络排空期限
    std::string version_file;              // 可选控制文件；非空才启用 SIGUSR1 热加载
};

/**
 * 从默认值、可选 JSON 配置文件和 CLI 覆盖得到完整配置。
 * 配置文件仅接受 schema_version=1 的扁平对象；CLI 选项成对且不可重复。
 */
[[nodiscard]] base::Result<ServerSettings> load_server_settings(
    const std::vector<std::string> &arguments);

/**
 * 为既有 OnlineServerConfig 绑定 settings.listen_address 借用并推导地址族，不执行 I/O。
 * 返回配置的监听地址指向 settings.listen_address，调用者须保持其稳定。
 */
[[nodiscard]] OnlineServerConfig online_config(const ServerSettings &settings);

} // namespace finch::server

#endif // SERVER_SETTINGS_HPP
