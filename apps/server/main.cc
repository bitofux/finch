/*
 * PROJECT : FINCH
 * FILE    : main.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : finch-server 在线服务进程入口
 */

#include <chrono>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <finch/io/signalfd_source.hpp>
#include <finch/server/server_settings.hpp>
#include <finch/server/snapshot_reloader.hpp>

namespace {

constexpr const char *help =
    R"(用法：finch-server --snapshot <父目录> --version <uint64> [选项]
默认监听 127.0.0.1，支持 PING、SERVER_INFO、SEARCH 与 SUGGEST；固定快照，停止时限时排空网络输出。
--log-level off|debug|info|warn|error（默认 info） --log-file 全新日志文件（启用时默认 stderr）
--log-max-bytes 2048..1073741824（默认 10485760） --log-max-files 1..20（默认 3 份归档）
--config JSON 文件（schema_version=1；默认值→文件→CLI；启动时读取）
--listen-address 数值 IPv4/IPv6 --port 0..65535（默认 0） --backlog 1..2147483647（默认 128）
--workers 1..64（未配置时按 CPU 核数减一，至少 1，最多 64）；由调用线程驱动唯一 Reactor
--task-capacity 1..1024（默认 128） --run-ms 0..86400000（默认 0，等待停止信号）
--shutdown-ms 0..86400000（默认 1000，网络排空期限；仍安全等待 worker 退出）
--idle-timeout-ms 0..86400000 --request-timeout-ms 0..86400000（默认均 0 关闭）
--max-connections 1..65536（默认 256） --completion-capacity 1..65536（默认 256）
--completion-budget/--io-attempt-budget/--accept-attempt-budget 1..1024（默认 16）
--read-byte-budget/--write-byte-budget 1..1048600（默认 65536） --max-body-bytes 2..1048576
--output-low-bytes/--output-high-bytes/--output-hard-bytes 0..1048600（全 0 自动）
--tcp-no-delay on|off --reuse-address on|off（默认 off）
--tokenizer english|cppjieba --stopwords 文件 --dictionary 文件 --model 文件
--user-dictionary 文件 --hmm on|off（中文资源须与索引快照相容）
--max-query-bytes 1..65536 --max-top-k 1..100 --max-work 1..50000000
--max-output-bytes 1..1048576 --max-snapshot-bytes 1..536870912 --max-resource-bytes 1..16777216
--cache-capacity 0..4096（默认 0 关闭） --cache-bytes 1..67108864 --cache-max-value-bytes 1..1048576
--version-file 控制文件（内容为目标版本号；配置后收到 SIGUSR1 才热加载，默认不启用）
--help 显示帮助
)";

} // namespace

int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << help;
        std::cout.flush();
        return std::cout ? 0 : 3;
    }

    using namespace finch::observability;
    std::unique_ptr<Logger> logger;
    bool logging_requested = false;
    std::optional<std::uint64_t> index_version;
    const auto emit = [&logger, &index_version](
                          Event event, Code code = Code::ok, int native = 0) noexcept {
        if (!logger) {
            return;
        }
        Record record;
        record.event = event;
        record.code = code;
        record.native_error = native;
        record.index_version = index_version;
        record.level = event == Event::server_failed ? Level::error : Level::info;
        logger->write(record);
    };

    try {
        std::vector<std::string> arguments(argv + 1, argv + argc);
        auto configured = finch::server::load_server_settings(arguments);
        if (!configured) {
            std::cerr << "配置加载失败，context=" << configured.error().context << "，"
                      << configured.error().message << '\n';
            return 2;
        }
        auto settings = std::move(configured).value();
        // 在任何线程和资源创建前建立继承策略；此后 pending 信号不会恢复默认动作
        // 配置了 version_file 才额外接管 SIGUSR1，否则保持原有信号集合
        const bool hot_reload = !settings.version_file.empty();
        if (const auto error = finch::io::block_termination_signals(hot_reload)) {
            std::cerr << "终止信号屏蔽失败，errno=" << error.value() << '\n';
            return 1;
        }
        // stdout/stderr 可能是已关闭管道；忽略 SIGPIPE，让写失败走流状态和退出码 3
        if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
            std::cerr << "无法设置 SIGPIPE 策略\n";
            return 1;
        }
        logging_requested = settings.log.level != Level::off;
        auto initialized = Logger::create(
            settings.log.level, settings.log.file, settings.log.rotation);
        if (!initialized) {
            std::cerr << "日志初始化失败，context=" << initialized.error().context << '\n';
            return 1;
        }
        logger = std::move(initialized).value();
        emit(Event::server_starting);

        auto config = finch::server::online_config(settings);
        config.logger = logger.get();
        config.reactor.termination_signals = true;
        config.reactor.reload_signal = hot_reload;
        const auto version_file = settings.version_file;
        const auto duration = settings.run_ms;
        const auto shutdown_ms = settings.shutdown_ms;
        const auto log_off = settings.log.level == Level::off;

        // 只在入口装载固定快照与查询资源；worker 不读取路径或重新装载
        auto loaded = finch::service::SearchService::create(std::move(settings.service));
        if (!loaded) {
            if (log_off) {
                std::cerr << "服务装载失败，context=" << loaded.error().context << '\n';
            }
            emit(Event::server_failed, Code::service_load);
            return 1;
        }
        index_version = loaded.value()->index_version();
        auto created = finch::server::OnlineServer::create(std::move(loaded).value(), config);
        if (auto *error = std::get_if<std::error_code>(&created)) {
            if (log_off) {
                std::cerr << "服务启动失败，errno=" << error->value() << '\n';
            }
            emit(Event::server_failed, Code::server_io, error->value());
            return 1;
        }
        auto server =
            std::move(std::get<std::unique_ptr<finch::server::OnlineServer>>(created));
        emit(Event::server_started);
        std::cout << "PORT " << server->port() << '\n';
        std::cout.flush();
        if (!std::cout) {
            return 3;
        }

        std::unique_ptr<finch::server::SnapshotReloader> reloader;
        if (hot_reload) {
            reloader = std::make_unique<finch::server::SnapshotReloader>(
                *server, version_file, logger.get());
        }

        std::uint64_t metric_sample = 0;
        const auto emit_metrics = [&]() noexcept {
            if (!logger->enabled(Level::info)) {
                return;
            }
            metric_sample = add(metric_sample, 1);
            try {
                logger->write_metrics(server->metrics(), metric_sample);
            } catch (...) {
                // 观察异常只丢当前样本，不改变业务停止结果
            }
        };
        const auto begin = std::chrono::steady_clock::now();
        auto last_metrics = begin;
        while (true) {
            if (duration != 0
                && std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now() - begin)
                           .count()
                       >= static_cast<std::int64_t>(duration)) {
                break;
            }
            if (const auto error = server->run_once(20)) {
                if (log_off) {
                    std::cerr << "服务运行失败，errno=" << error.value() << '\n';
                }
                emit(Event::server_failed, Code::server_io, error.value());
                return 1;
            }
            if (server->shutdown_signal() != 0) {
                break;
            }
            if (reloader) {
                for (auto n = server->take_reload_requests(); n != 0; --n) {
                    reloader->request();
                }
                reloader->poll();
            }
            const auto sampled = std::chrono::steady_clock::now();
            if (sampled - last_metrics >= std::chrono::seconds(1)) {
                last_metrics = sampled;
                emit_metrics();
            }
        }
        if (const auto error = server->shutdown(shutdown_ms)) {
            if (log_off) {
                std::cerr << "服务停止失败，errno=" << error.value() << '\n';
            }
            emit(Event::server_failed, Code::server_io, error.value());
            return 1;
        }
        emit_metrics();
        emit(Event::server_stopped);
        const auto report = server->report();
        std::cout << "{\"accepted\":" << report.accepted
                  << ",\"requests\":" << report.reactor.requests
                  << ",\"responses\":" << report.reactor.responses
                  << ",\"active\":" << report.reactor.active
                  << ",\"workers_succeeded\":" << report.workers.succeeded
                  << ",\"workers_failed\":" << report.workers.failed << "}\n";
        std::cout.flush();
        return std::cout ? 0 : 3;
    } catch (...) {
        emit(Event::server_failed, Code::local_exception);
        if (!logging_requested) {
            std::cerr << "服务本地资源或库异常。\n";
        }
        return 4;
    }
}
