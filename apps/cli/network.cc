/*
 * PROJECT : FINCH
 * FILE    : network.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : finch-cli 网络模式实现
 */

#include "network.hpp"

#include <charconv>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

#include <finch/protocol/client.hpp>
#include <finch/protocol/frame_codec.hpp>

namespace finch::cli {

const char *network_help() noexcept {
    return R"(
网络模式：finch-cli --network PING|SERVER_INFO|SEARCH|SUGGEST [选项]
  --host <数字IP>              IPv4 或 IPv6（默认 127.0.0.1，无 DNS）
  --port <N>                   服务端端口（必需，1..65535）
  --timeout-ms <N>             连接/发送/接收总期限（默认 5000，1..86400000）
  --request-id <N>             关联号（默认 1，非零 uint64）
  --max-response-bytes <N>     响应 Body 上限（默认 1048576，2..1048576）
  --query <文本>               SEARCH 必需
  --mode and|or                SEARCH 匹配方式（默认 or）
  --top-k <N>                  SEARCH/SUGGEST 返回条数（默认 10，1..100）
  --summary-window <N>         SEARCH 摘要窗口（默认 160，1..4096）
  --summary-context <N>        SEARCH 前文（默认 40，0..window-1）
  --key <词键>                 SUGGEST 必需
  --normalize-key              SUGGEST 规范化（默认关闭）
网络模式不接纳本地快照或分词资源选项；远端 ERROR 退出 5，诊断在 stderr。
)";
}

namespace {

[[noreturn]] void bad() {
    throw std::invalid_argument("非法网络模式参数；使用 --help 查看合同");
}

std::uint64_t number(const std::string &text) {
    std::uint64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()
        || std::to_string(value) != text) {
        bad();
    }
    return value;
}

} // namespace

int network_main(int argc, char **argv) {
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        std::cerr << "cli.signal: 无法设置 SIGPIPE 策略\n";
        return 1;
    }
    using namespace finch::protocol;
    ClientConfig config;
    Frame request{MessageType::ping, 0, 1, "{}"};
    try {
        if (argc < 3) {
            bad();
        }
        const std::string command = argv[2];
        if (command == "SERVER_INFO") {
            request.message_type = MessageType::server_info_request;
        } else if (command == "SEARCH") {
            request.message_type = MessageType::search_request;
        } else if (command == "SUGGEST") {
            request.message_type = MessageType::suggest_request;
        } else if (command != "PING") {
            bad();
        }

        nlohmann::json body = nlohmann::json::object();
        std::set<std::string> seen;
        std::uint64_t window = 160;
        std::uint64_t context = 40;
        for (int i = 3; i < argc; ++i) {
            const std::string flag = argv[i];
            if (!seen.insert(flag).second) {
                bad();
            }
            if (flag == "--normalize-key") {
                if (command != "SUGGEST") {
                    bad();
                }
                body["normalize_key"] = true;
                continue;
            }
            if (++i == argc) {
                bad();
            }
            const std::string value = argv[i];
            if (flag == "--host") {
                config.host = value;
            } else if (flag == "--port") {
                const auto port = number(value);
                if (!port || port > 65535) {
                    bad();
                }
                config.port = static_cast<std::uint16_t>(port);
            } else if (flag == "--timeout-ms") {
                config.timeout_ms = number(value);
            } else if (flag == "--max-response-bytes") {
                const auto cap = number(value);
                if (cap < 2 || cap > frame_max_body_bytes) {
                    bad();
                }
                config.max_response_bytes = static_cast<std::size_t>(cap);
            } else if (flag == "--request-id") {
                request.request_id = number(value);
                if (!request.request_id) {
                    bad();
                }
            } else if (flag == "--query" && command == "SEARCH") {
                body["query"] = value;
            } else if (flag == "--key" && command == "SUGGEST") {
                body["key"] = value;
            } else if (flag == "--top-k" && (command == "SEARCH" || command == "SUGGEST")) {
                const auto top_k = number(value);
                if (!top_k || top_k > 100) {
                    bad();
                }
                body["top_k"] = top_k;
            } else if (flag == "--mode" && command == "SEARCH") {
                if (value != "and" && value != "or") {
                    bad();
                }
                body["mode"] = value;
            } else if (flag == "--summary-window" && command == "SEARCH") {
                window = number(value);
                body["summary_window"] = window;
            } else if (flag == "--summary-context" && command == "SEARCH") {
                context = number(value);
                body["summary_context"] = context;
            } else {
                bad();
            }
        }
        if (!config.port || !config.timeout_ms || config.timeout_ms > 86400000
            || (command == "SEARCH"
                && (!seen.count("--query") || !window || window > 4096 || context >= window))
            || (command == "SUGGEST" && !seen.count("--key"))) {
            bad();
        }
        request.body = body.dump();
    } catch (const std::invalid_argument &error) {
        std::cerr << "cli.arguments: " << error.what() << '\n';
        return 2;
    } catch (const nlohmann::json::exception &) {
        std::cerr << "cli.arguments: 请求不是合法 UTF-8 JSON\n";
        return 2;
    }

    try {
        const auto result = exchange(config, request);
        if (!result) {
            std::cerr << result.error().context << ": " << result.error().message << '\n';
            return result.error().context == "client.config"
                           || result.error().context == "client.request"
                       ? 2
                       : 1;
        }
        const auto &response = result.value();
        if (response.message_type == MessageType::error_response) {
            std::cerr << "cli.remote status=" << response.status << ": " << response.body << '\n';
            return 5;
        }
        std::cout.write(response.body.data(), static_cast<std::streamsize>(response.body.size()));
        std::cout << '\n';
        std::cout.flush();
        if (!std::cout) {
            std::cerr << "cli.output: JSON 输出失败\n";
            return 3;
        }
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "cli.internal: " << error.what() << '\n';
        return 4;
    } catch (...) {
        std::cerr << "cli.internal: 未知异常\n";
        return 4;
    }
}

} // namespace finch::cli
