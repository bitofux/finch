/*
 * PROJECT : FINCH
 * FILE    : network.hpp
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : finch-cli 网络模式
 */

#ifndef NETWORK_HPP
#define NETWORK_HPP

namespace finch::cli {

/** 静态中文网络模式帮助；返回借用，进程生命内有效。 */
const char *network_help() noexcept;

/** 解析 --network 命令并执行单次交换；返回 CLI 退出码。 */
int network_main(int argc, char **argv);

} // namespace finch::cli

#endif // NETWORK_HPP
