/*
 * PROJECT : FINCH
 * FILE    : server_settings.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 服务启动配置加载实现
 */

#include <finch/server/server_settings.hpp>

#include <arpa/inet.h>
#include <charconv>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

#include <finch/config/flat_json.hpp>
#include <finch/protocol/connection.hpp>

namespace finch::server {

namespace {

using Output = base::Result<void>;

enum class Kind {
    number,
    text,
    boolean
};

using NumberSetter = Output (*)(ServerSettings &, std::uint64_t);
using TextSetter = Output (*)(ServerSettings &, const std::string &);
using FlagSetter = Output (*)(ServerSettings &, bool);

// 未经配置时的 worker 数：CPU 密集查询，保留一个核给调用线程
std::size_t default_workers() noexcept {
    const auto hardware = std::thread::hardware_concurrency();
    const auto count = hardware > 1 ? static_cast<std::size_t>(hardware - 1) : 1U;
    return count > 64 ? 64 : count;
}

// 解析规范十进制非负整数：不接受符号、前导零、空串和多余字符
bool parse_canonical_uint(std::string_view text, std::uint64_t &value) noexcept {
    if (text.empty() || (text.size() > 1 && text.front() == '0')) {
        return false;
    }
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

// 拒绝配置并携带稳定错误上下文
Output reject(const char *context, std::string message) {
    return Output::failure({std::move(message), context});
}

// 数值监听地址：含冒号按 IPv6，否则按 IPv4，拒绝 DNS 与 zone
Output validate_address(const std::string &text) {
    unsigned char bytes[16]{};
    const int family = text.find(':') == std::string::npos ? AF_INET : AF_INET6;
    if (::inet_pton(family, text.c_str(), bytes) != 1) {
        return reject("config.value", "监听地址必须是数值 IPv4 或 IPv6");
    }
    return Output::success();
}

// 字段表是文件类型、单字段范围与赋值的唯一入口
struct Field {
    const char *key;
    Kind kind;
    std::uint64_t min = 0;
    std::uint64_t max = 0;
    NumberSetter set_number = nullptr;
    TextSetter set_text = nullptr;
    FlagSetter set_flag = nullptr;
};

constexpr Field text(const char *key, TextSetter set) {
    return {key, Kind::text, 0, 0, nullptr, set, nullptr};
}

constexpr Field flag(const char *key, FlagSetter set) {
    return {key, Kind::boolean, 0, 0, nullptr, nullptr, set};
}

constexpr Field integer(const char *key, std::uint64_t min, std::uint64_t max, NumberSetter set) {
    return {key, Kind::number, min, max, set, nullptr, nullptr};
}

const Field fields[] = {
    text("snapshot", [](ServerSettings &s, const std::string &v) {
        s.service.parent = v;
        return Output::success();
    }),
    text("version", [](ServerSettings &s, const std::string &v) {
        std::uint64_t version = 0;
        if (!parse_canonical_uint(v, version)) {
            return reject("config.value", "version 必须为规范 uint64 十进制字符串");
        }
        s.service.version = version;
        return Output::success();
    }),
    text("log_level", [](ServerSettings &s, const std::string &v) {
        return observability::apply_log_option(s.log, "log-level", v);
    }),
    text("log_file", [](ServerSettings &s, const std::string &v) {
        return observability::apply_log_option(s.log, "log-file", v);
    }),
    integer("log_max_bytes", 2048, 1073741824, [](ServerSettings &s, std::uint64_t n) {
        const auto text_value = std::to_string(n);
        return observability::apply_log_option(s.log, "log-max-bytes", text_value);
    }),
    integer("log_max_files", 1, 20, [](ServerSettings &s, std::uint64_t n) {
        const auto text_value = std::to_string(n);
        return observability::apply_log_option(s.log, "log-max-files", text_value);
    }),
    text("listen_address", [](ServerSettings &s, const std::string &v) {
        auto valid = validate_address(v);
        if (!valid) {
            return valid;
        }
        s.listen_address = v;
        return Output::success();
    }),
    text("tokenizer", [](ServerSettings &s, const std::string &v) {
        if (v != "english" && v != "cppjieba") {
            return reject("config.value", "未知分词器");
        }
        s.service.tokenizer = v;
        return Output::success();
    }),
    text("stopwords", [](ServerSettings &s, const std::string &v) {
        s.service.stopwords = v;
        return Output::success();
    }),
    text("dictionary", [](ServerSettings &s, const std::string &v) {
        s.service.dictionary = v;
        return Output::success();
    }),
    text("model", [](ServerSettings &s, const std::string &v) {
        s.service.model = v;
        return Output::success();
    }),
    text("user_dictionary", [](ServerSettings &s, const std::string &v) {
        s.service.user = v;
        return Output::success();
    }),
    flag("hmm", [](ServerSettings &s, bool v) {
        s.service.hmm = v;
        return Output::success();
    }),
    flag("tcp_no_delay", [](ServerSettings &s, bool v) {
        s.server.reactor.tcp_no_delay = v;
        return Output::success();
    }),
    flag("reuse_address", [](ServerSettings &s, bool v) {
        s.server.listen.reuse_address = v;
        return Output::success();
    }),
    integer("port", 0, 65535, [](ServerSettings &s, std::uint64_t n) {
        s.server.listen.port = static_cast<std::uint16_t>(n);
        return Output::success();
    }),
    integer("backlog", 1, INT_MAX, [](ServerSettings &s, std::uint64_t n) {
        s.server.listen.backlog = static_cast<int>(n);
        return Output::success();
    }),
    integer("workers", 1, 64, [](ServerSettings &s, std::uint64_t n) {
        s.server.workers = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("task_capacity", 1, 1024, [](ServerSettings &s, std::uint64_t n) {
        s.server.task_capacity = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("max_connections", 1, 65536, [](ServerSettings &s, std::uint64_t n) {
        s.server.connection.max_connections = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("io_attempt_budget", 1, 1024, [](ServerSettings &s, std::uint64_t n) {
        s.server.connection.io_attempt_budget = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("completion_capacity", 1, 65536, [](ServerSettings &s, std::uint64_t n) {
        s.server.completion_capacity = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("completion_budget", 1, 1024, [](ServerSettings &s, std::uint64_t n) {
        s.server.completion_budget = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("accept_attempt_budget", 1, 1024, [](ServerSettings &s, std::uint64_t n) {
        s.server.reactor.accept_attempt_budget = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("max_body_bytes", 2, 1048576, [](ServerSettings &s, std::uint64_t n) {
        s.server.connection.max_body_bytes = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("read_byte_budget", 1, 1048600, [](ServerSettings &s, std::uint64_t n) {
        s.server.connection.read_byte_budget = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("write_byte_budget", 1, 1048600, [](ServerSettings &s, std::uint64_t n) {
        s.server.connection.write_byte_budget = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("output_low_bytes", 0, 1048600, [](ServerSettings &s, std::uint64_t n) {
        s.server.connection.output.low_bytes = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("output_high_bytes", 0, 1048600, [](ServerSettings &s, std::uint64_t n) {
        s.server.connection.output.high_bytes = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("output_hard_bytes", 0, 1048600, [](ServerSettings &s, std::uint64_t n) {
        s.server.connection.output.hard_bytes = static_cast<std::size_t>(n);
        return Output::success();
    }),
    integer("idle_timeout_ms", 0, 86400000, [](ServerSettings &s, std::uint64_t n) {
        s.server.connection.idle_timeout_ms = static_cast<std::int64_t>(n);
        return Output::success();
    }),
    integer("request_timeout_ms", 0, 86400000, [](ServerSettings &s, std::uint64_t n) {
        s.server.connection.request_timeout_ms = static_cast<std::int64_t>(n);
        return Output::success();
    }),
    integer("run_ms", 0, 86400000, [](ServerSettings &s, std::uint64_t n) {
        s.run_ms = n;
        return Output::success();
    }),
    integer("shutdown_ms", 0, 86400000, [](ServerSettings &s, std::uint64_t n) {
        s.shutdown_ms = static_cast<std::int64_t>(n);
        return Output::success();
    }),
    integer("max_query_bytes", 1, 65536, [](ServerSettings &s, std::uint64_t n) {
        s.service.query_bytes = n;
        return Output::success();
    }),
    integer("max_top_k", 1, 100, [](ServerSettings &s, std::uint64_t n) {
        s.service.max_k = n;
        return Output::success();
    }),
    integer("max_work", 1, 50000000, [](ServerSettings &s, std::uint64_t n) {
        s.service.work = n;
        return Output::success();
    }),
    integer("max_output_bytes", 1, 1048576, [](ServerSettings &s, std::uint64_t n) {
        s.service.output_bytes = n;
        return Output::success();
    }),
    integer("max_snapshot_bytes", 1, 536870912, [](ServerSettings &s, std::uint64_t n) {
        s.service.snapshot_bytes = n;
        return Output::success();
    }),
    integer("max_resource_bytes", 1, 16777216, [](ServerSettings &s, std::uint64_t n) {
        s.service.resource_bytes = n;
        return Output::success();
    }),
    integer("cache_capacity", 0, 4096, [](ServerSettings &s, std::uint64_t n) {
        s.service.cache.capacity = n;
        return Output::success();
    }),
    integer("cache_bytes", 1, 67108864, [](ServerSettings &s, std::uint64_t n) {
        s.service.cache.bytes = n;
        return Output::success();
    }),
    integer("cache_max_value_bytes", 1, 1048576, [](ServerSettings &s, std::uint64_t n) {
        s.service.cache.max_value_bytes = n;
        return Output::success();
    }),
    text("version_file", [](ServerSettings &s, const std::string &v) {
        s.version_file = v;
        return Output::success();
    })};

const Field *find_field(std::string_view key) {
    for (const auto &candidate : fields) {
        if (key == candidate.key) {
            return &candidate;
        }
    }
    return nullptr;
}

Output apply(ServerSettings &settings, const Field &field, std::string_view value) {
    if (value.empty() || value.find('\0') != std::string_view::npos) {
        return reject("config.value", std::string("字段为空或含 NUL：") + field.key);
    }
    switch (field.kind) {
        case Kind::text:
            return field.set_text(settings, std::string(value));
        case Kind::boolean:
            if (value != "on" && value != "off") {
                return reject("config.value", "开关必须为 on 或 off");
            }
            return field.set_flag(settings, value == "on");
        case Kind::number: {
            std::uint64_t number = 0;
            if (!parse_canonical_uint(value, number) || number < field.min
                || number > field.max) {
                return reject("config.value", std::string("整数格式或范围非法：") + field.key);
            }
            return field.set_number(settings, number);
        }
    }
    return reject("config.value", "字段类型非法");
}

} // namespace

base::Result<ServerSettings> load_server_settings(
    const std::vector<std::string> &arguments) {
    using Result = base::Result<ServerSettings>;
    // 1. 默认值：日志、服务、网络与硬件相关 worker 数
    ServerSettings settings;
    settings.server.workers = default_workers();

    // 2. 先解析 CLI，确保未知/重复/成对结构在任何文件 I/O 前被拒绝
    std::set<std::string> cli_seen;
    std::vector<std::pair<std::string, std::string>> overrides;
    std::string config_path;
    if (arguments.size() % 2 != 0) {
        return Result::failure({"选项缺少值或格式非法", "config.argument"});
    }
    for (std::size_t i = 0; i < arguments.size(); i += 2) {
        const auto &flag = arguments[i];
        const auto &value = arguments[i + 1];
        if (flag.size() < 3 || flag.compare(0, 2, "--") != 0
            || !cli_seen.insert(flag).second || value.empty()) {
            return Result::failure({"选项重复、缺值或格式非法", "config.argument"});
        }
        if (flag == "--config") {
            config_path = value;
            continue;
        }
        auto key = flag.substr(2);
        // CLI 只接受 kebab-case，文件只接受 snake_case，不引入别名
        if (key.find('_') != std::string::npos) {
            return Result::failure({"未知命令行选项", "config.argument"});
        }
        for (auto &c : key) {
            if (c == '-') {
                c = '_';
            }
        }
        if (find_field(key) == nullptr) {
            return Result::failure({"未知命令行选项：" + flag, "config.argument"});
        }
        overrides.emplace_back(std::move(key), value);
    }

    // 3. 可选配置文件：独立检查每个字段，不能用 CLI 覆盖掩盖非法值
    std::set<std::string> supplied;
    if (!config_path.empty()) {
        auto object = config::read_flat_object(config_path);
        if (!object) {
            return Result::failure(object.error());
        }
        const auto &values = object.value();
        const auto schema = values.find("schema_version");
        if (schema == values.end()
            || !std::holds_alternative<std::uint64_t>(schema->second)
            || std::get<std::uint64_t>(schema->second) != 1) {
            return Result::failure({"schema_version 必须为整数 1", "config.json"});
        }
        for (const auto &[key, value] : values) {
            if (key == "schema_version") {
                continue;
            }
            const auto *field = find_field(key);
            if (field == nullptr) {
                return Result::failure({"未知配置字段：" + key, "config.argument"});
            }
            std::string converted;
            if (field->kind == Kind::text) {
                if (!std::holds_alternative<std::string>(value)) {
                    return Result::failure({"配置字段类型错误：" + key, "config.value"});
                }
                converted = std::get<std::string>(value);
            } else if (field->kind == Kind::boolean) {
                if (!std::holds_alternative<bool>(value)) {
                    return Result::failure({"配置字段类型错误：" + key, "config.value"});
                }
                converted = std::get<bool>(value) ? "on" : "off";
            } else {
                if (!std::holds_alternative<std::uint64_t>(value)) {
                    return Result::failure({"配置字段类型错误：" + key, "config.value"});
                }
                converted = std::to_string(std::get<std::uint64_t>(value));
            }
            auto applied = apply(settings, *field, converted);
            if (!applied) {
                return Result::failure(applied.error());
            }
            supplied.insert(key);
        }
    }

    // 4. 显式 CLI 覆盖：所有值仍按单字段规则检查
    for (const auto &[key, value] : overrides) {
        const auto *field = find_field(key);
        auto applied = apply(settings, *field, value);
        if (!applied) {
            return Result::failure(applied.error());
        }
        supplied.insert(key);
    }

    // 5. 合并后检查必需字段与跨字段关系
    if (!supplied.count("snapshot") || !supplied.count("version")) {
        return Result::failure({"必须显式指定 snapshot 和 version", "config.required"});
    }
    auto log_valid = observability::validate_log_settings(settings.log);
    if (!log_valid) {
        return Result::failure(log_valid.error());
    }
    const auto &service = settings.service;
    if ((service.tokenizer == "english"
            && (supplied.count("hmm") || !service.dictionary.empty()
                || !service.model.empty() || !service.user.empty()))
        || (service.tokenizer == "cppjieba"
            && (service.dictionary.empty() || service.model.empty()))) {
        return Result::failure({"分词器资源不相容", "config.value"});
    }
    try {
        (void)protocol::checked_output_watermarks(
            settings.server.connection.max_body_bytes, settings.server.connection.output);
    } catch (const std::invalid_argument &) {
        return Result::failure({"输出水位不相容", "config.value"});
    }
    const auto &cache = settings.service.cache;
    if (cache.max_value_bytes > cache.bytes) {
        return Result::failure({"缓存单值上限不能超过总字节预算", "config.value"});
    }
    return Result::success(std::move(settings));
}

OnlineServerConfig online_config(const ServerSettings &settings) {
    auto config = settings.server;
    config.listen.address = settings.listen_address;
    config.listen.family = settings.listen_address.find(':') == std::string::npos
                               ? io::IpFamily::v4
                               : io::IpFamily::v6;
    return config;
}

} // namespace finch::server
