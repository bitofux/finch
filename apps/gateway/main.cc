/*
 * PROJECT : FINCH
 * FILE    : main.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : finch-gateway 进程：接入线程 + 有界线程池
 */

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <iostream>
#include <memory>
#include <poll.h>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <finch/concurrency/worker_pool.hpp>
#include <finch/gateway/access_log.hpp>
#include <finch/gateway/options.hpp>
#include <finch/io/listener.hpp>
#include <finch/io/signalfd_source.hpp>

namespace {

constexpr const char *help =
    R"(用法：finch-gateway --backend-port <端口> [选项]
--backend-host 数字 IP（默认 127.0.0.1）
--listen-address 回环地址 127.x.x.x 或 ::1（默认 127.0.0.1；对外须经反向代理）
--port 0..65535（默认 0） --workers 1..64（默认 16） --queue-capacity 1..1024（默认 64）
--read-timeout-ms（默认 5000） --backend-timeout-ms（默认 3000） --write-timeout-ms（默认 5000）
--log-file 访问日志文件（追加；默认 stderr） --help 显示帮助
)";

constexpr std::size_t accept_batch = 64;

int run(const finch::gateway::GatewayOptions &options) {
    using namespace finch;
    // 在任何线程创建前屏蔽终止信号，worker 继承屏蔽字
    if (const auto error = io::block_termination_signals()) {
        std::cerr << "终止信号屏蔽失败，errno=" << error.value() << '\n';
        return 1;
    }
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        std::cerr << "无法设置 SIGPIPE 策略\n";
        return 1;
    }
    auto log = gateway::AccessLog::create(options.log_file);
    if (!log) {
        std::cerr << "访问日志初始化失败: " << options.log_file << '\n';
        return 1;
    }
    auto signals = io::create_termination_signalfd();
    if (const auto *error = std::get_if<std::error_code>(&signals)) {
        std::cerr << "signalfd 创建失败，errno=" << error->value() << '\n';
        return 1;
    }
    auto &signal_fd = std::get<io::UniqueFd>(signals);

    io::ListenConfig listen;
    listen.family = options.listen_address.find(':') == std::string::npos ? io::IpFamily::v4
                                                                          : io::IpFamily::v6;
    listen.address = options.listen_address;
    listen.port = options.port;
    listen.reuse_address = true; // 网关先关闭连接，重启时端口上会有 TIME_WAIT
    auto created = io::Listener::create(listen);
    if (const auto *error = std::get_if<std::error_code>(&created)) {
        std::cerr << "监听失败，errno=" << error->value() << '\n';
        return 1;
    }
    auto &listener = std::get<io::Listener>(created);

    // context 与日志的生命周期长于线程池
    gateway::GatewayContext context;
    context.config = options.config;
    context.on_access = [&log](const gateway::AccessRecord &record) { log.value()->write(record); };
    concurrency::WorkerPool pool(options.workers, options.queue_capacity);

    std::cout << "PORT " << listener.port() << '\n';
    std::cout.flush();
    if (!std::cout) return 3;

    std::array<io::UniqueFd, accept_batch> slots;
    int status = 0;
    for (;;) {
        pollfd items[2] = {{signal_fd.get(), POLLIN, 0}, {listener.get(), POLLIN, 0}};
        if (::poll(items, 2, -1) < 0) {
            if (errno == EINTR) continue;
            std::cerr << "poll 失败，errno=" << errno << '\n';
            status = 1;
            break;
        }
        if (items[0].revents != 0) {
            const auto drained = io::drain_termination_signalfd(signal_fd.get());
            if (drained.state == io::SignalFdDrainState::failed) {
                std::cerr << "读取信号失败，errno=" << drained.error.value() << '\n';
                status = 1;
                break;
            }
            if (drained.signal_number != 0) break;
        }
        if (items[1].revents == 0) continue;
        const auto batch = listener.accept_into(slots.data(), slots.size(), slots.size());
        for (std::size_t i = 0; i < batch.accepted; ++i) {
            auto task = std::make_unique<gateway::GatewayTask>(std::move(slots[i]), context);
            auto *gateway_task = task.get();
            std::unique_ptr<concurrency::WorkerTask> source = std::move(task);
            if (pool.try_submit(source) != concurrency::TaskSubmitResult::accepted) {
                // 未接受时任务仍归本线程所有
                context.on_access(gateway::reject_overloaded(gateway_task->release(), context));
            }
        }
        if (batch.stop == io::AcceptStop::error) {
            // 例如 fd 耗尽：监听 fd 会一直可读，退避避免空转
            std::cerr << "accept 失败，errno=" << batch.error.value() << '\n';
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    // 停止：不再接入；排队中的连接直接 503；处理中的连接做完
    (void)listener.close();
    context.stopping = true;
    pool.request_stop();
    pool.join();
    return status;
}

} // namespace

int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << help;
        std::cout.flush();
        return std::cout ? 0 : 3;
    }
    try {
        auto options = finch::gateway::parse_gateway_options({argv + 1, argv + argc});
        if (!options) {
            std::cerr << "参数错误: " << options.error().message << '\n';
            return 2;
        }
        return run(options.value());
    } catch (const std::exception &error) {
        std::cerr << "网关异常退出: " << error.what() << '\n';
        return 1;
    }
}
