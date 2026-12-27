/*
 * PROJECT : FINCH
 * FILE    : test_network.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : finch-cli --network 进程入口测试
 */

#include "../support/check.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
namespace fs = std::filesystem;

struct Child {
    pid_t pid = -1; // 子进程号
    int out = -1;   // stdout 管道读端
    int err = -1;   // stderr 管道读端
};

struct RunResult {
    int code = -1;   // 子进程退出码
    std::string out; // stdout 全量内容
    std::string err; // stderr 全量内容
};

Child start(const fs::path &program, const std::vector<std::string> &args) {
    int out_pipe[2]{};
    int err_pipe[2]{};
    CHECK(::pipe(out_pipe) == 0);
    CHECK(::pipe(err_pipe) == 0);
    std::vector<std::string> owned;
    owned.reserve(args.size() + 1);
    owned.push_back(program.string());
    owned.insert(owned.end(), args.begin(), args.end());
    std::vector<char *> argv;
    for (auto &value : owned) {
        argv.push_back(value.data());
    }
    argv.push_back(nullptr);
    const pid_t pid = ::fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        (void)::dup2(out_pipe[1], STDOUT_FILENO);
        (void)::dup2(err_pipe[1], STDERR_FILENO);
        ::close(out_pipe[0]);
        ::close(out_pipe[1]);
        ::close(err_pipe[0]);
        ::close(err_pipe[1]);
        ::execv(program.c_str(), argv.data());
        ::_exit(127);
    }
    ::close(out_pipe[1]);
    ::close(err_pipe[1]);
    return {pid, out_pipe[0], err_pipe[0]};
}

int finish(Child child, std::string &out, std::string &err) {
    bool out_open = true;
    bool err_open = true;
    bool exited = false;
    int status = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (out_open || err_open || !exited) {
        CHECK(std::chrono::steady_clock::now() < deadline);
        pollfd fds[2]{};
        nfds_t count = 0;
        int out_index = -1;
        int err_index = -1;
        if (out_open) {
            out_index = static_cast<int>(count);
            fds[count++] = {child.out, POLLIN, 0};
        }
        if (err_open) {
            err_index = static_cast<int>(count);
            fds[count++] = {child.err, POLLIN, 0};
        }
        const int ready = count ? ::poll(fds, count, 50) : 0;
        if (ready < 0 && errno == EINTR) {
            continue;
        }
        auto drain = [&](int index, int fd, std::string &sink, bool &open) {
            if (index < 0 || !(fds[index].revents & (POLLIN | POLLHUP | POLLERR))) {
                return;
            }
            char buffer[1024];
            ssize_t received = 0;
            do {
                received = ::read(fd, buffer, sizeof buffer);
            } while (received < 0 && errno == EINTR);
            if (received > 0) {
                sink.append(buffer, static_cast<std::size_t>(received));
            } else if (received == 0 || (received < 0 && errno != EAGAIN)) {
                open = false;
            }
        };
        drain(out_index, child.out, out, out_open);
        drain(err_index, child.err, err, err_open);
        if (!exited) {
            const pid_t result = ::waitpid(child.pid, &status, WNOHANG);
            if (result == child.pid) {
                exited = true;
            } else {
                CHECK(result == 0 || (result < 0 && errno == EINTR));
            }
        }
    }
    ::close(child.out);
    ::close(child.err);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

RunResult run(const fs::path &program, const std::vector<std::string> &args) {
    RunResult result;
    result.code = finish(start(program, args), result.out, result.err);
    return result;
}

std::uint64_t get_be(const std::string &bytes, std::size_t offset, std::size_t width) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < width; ++i) {
        value = value * 256 + static_cast<unsigned char>(bytes[offset + i]);
    }
    return value;
}

void put_be(std::string &bytes, std::size_t offset, std::size_t width, std::uint64_t value) {
    for (std::size_t i = width; i != 0; --i) {
        bytes[offset + i - 1] = static_cast<char>(value % 256);
        value /= 256;
    }
}

std::string receive_exact(int fd, std::size_t size) {
    std::string bytes(size, '\0');
    std::size_t offset = 0;
    while (offset < size) {
        const auto received = ::recv(fd, bytes.data() + offset, size - offset, 0);
        if (received < 0 && errno == EINTR) {
            continue;
        }
        CHECK(received > 0);
        offset += static_cast<std::size_t>(received);
    }
    return bytes;
}

void send_all(int fd, const std::string &bytes) {
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto sent = ::send(fd, bytes.data() + offset, bytes.size() - offset, MSG_NOSIGNAL);
        CHECK(sent > 0);
        offset += static_cast<std::size_t>(sent);
    }
}

struct Request {
    std::uint16_t type = 0;   // 请求消息类型
    std::uint64_t id = 0;     // 请求关联号
    std::string body;         // 原始请求 Body
};

Request read_request(int fd) {
    const auto header = receive_exact(fd, 24);
    CHECK(header.compare(0, 4, "FINC") == 0);
    CHECK(static_cast<unsigned char>(header[4]) == 1);
    CHECK(static_cast<unsigned char>(header[5]) == 24);
    CHECK(get_be(header, 8, 2) == 0);
    CHECK(get_be(header, 10, 2) == 0);
    const auto length = get_be(header, 12, 4);
    CHECK(length >= 2 && length <= 1048576);
    return {static_cast<std::uint16_t>(get_be(header, 6, 2)), get_be(header, 16, 8),
        receive_exact(fd, static_cast<std::size_t>(length))};
}

std::string wire(std::uint16_t type, std::uint16_t status, std::uint64_t id,
    const std::string &body) {
    std::string bytes = "FINC";
    bytes.resize(24, '\0');
    bytes[4] = 1;
    bytes[5] = 24;
    put_be(bytes, 6, 2, type);
    put_be(bytes, 10, 2, status);
    put_be(bytes, 12, 4, body.size());
    put_be(bytes, 16, 8, id);
    return bytes + body;
}

// 启动只服务一次的 loopback 对端，返回监听端口
std::uint16_t serve_once(std::thread &peer, std::function<void(int)> handler) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    CHECK(fd >= 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(::bind(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0);
    socklen_t length = sizeof(address);
    CHECK(::getsockname(fd, reinterpret_cast<sockaddr *>(&address), &length) == 0);
    CHECK(::listen(fd, 1) == 0);
    peer = std::thread([fd, handler] {
        const int client = ::accept(fd, nullptr, nullptr);
        if (client >= 0) {
            handler(client);
            ::close(client);
        }
        ::close(fd);
    });
    return ntohs(address.sin_port);
}

} // namespace

int main() {
    const auto bin = fs::read_symlink("/proc/self/exe").parent_path();
    const auto cli = bin / "finch-cli";

    // 1. 顶层帮助与参数错误：不混入本地快照选项
    {
        auto help = run(cli, {"--help"});
        CHECK(help.code == 0);
        CHECK(help.out.find("用法：finch-cli") != std::string::npos);
        CHECK(help.out.find("网络模式：finch-cli --network") != std::string::npos);
        CHECK(help.err.empty());

        auto missing = run(cli, {"--network"});
        CHECK(missing.code == 2 && missing.out.empty());
        CHECK(missing.err.find("cli.arguments") != std::string::npos);
        auto unknown = run(cli, {"--network", "NOPE", "--port", "1"});
        CHECK(unknown.code == 2);
        auto no_port = run(cli, {"--network", "PING"});
        CHECK(no_port.code == 2);
        auto mixed = run(cli, {"--network", "SEARCH", "--snapshot", "x", "--version", "1",
                            "--query", "q", "--port", "1"});
        CHECK(mixed.code == 2);
        auto hostname = run(cli, {"--network", "PING", "--host", "localhost", "--port", "1"});
        CHECK(hostname.code == 2);
        CHECK(hostname.err.find("client.config") != std::string::npos);
        auto bad_window = run(cli, {"--network", "SEARCH", "--port", "1", "--query", "q",
                                 "--summary-window", "10", "--summary-context", "10"});
        CHECK(bad_window.code == 2);
    }

    // 2. PING：请求头与关联号正确，响应 Body 原样输出加 LF
    {
        std::thread peer;
        const auto port =
            serve_once(peer, [](int client) {
                const auto request = read_request(client);
                CHECK(request.type == 1);
                CHECK(request.id == 9);
                CHECK(request.body == "{}");
                send_all(client, wire(0x8001, 0, 9, "{}"));
            });
        auto result = run(cli, {"--network", "PING", "--host", "127.0.0.1", "--port",
                             std::to_string(port), "--request-id", "9", "--timeout-ms", "1000"});
        peer.join();
        CHECK(result.code == 0);
        CHECK(result.out == "{}\n");
        CHECK(result.err.empty());
    }

    // 3. SERVER_INFO
    {
        std::thread peer;
        const auto port =
            serve_once(peer, [](int client) {
                const auto request = read_request(client);
                CHECK(request.type == 2);
                CHECK(request.id == 1);
                CHECK(request.body == "{}");
                send_all(client, wire(0x8002, 0, 1, R"({"protocol_version":1})"));
            });
        auto result = run(cli, {"--network", "SERVER_INFO", "--port", std::to_string(port)});
        peer.join();
        CHECK(result.code == 0);
        CHECK(result.out == "{\"protocol_version\":1}\n");
        CHECK(result.err.empty());
    }

    // 4. SEARCH：业务选项写入请求 Body
    {
        std::thread peer;
        const auto port =
            serve_once(peer, [](int client) {
                const auto request = read_request(client);
                CHECK(request.type == 3);
                CHECK(request.id == 11);
                CHECK(request.body
                    == R"({"mode":"and","query":"hello world","summary_context":20,"summary_window":200,"top_k":3})");
                send_all(client, wire(0x8003, 0, 11, R"({"results":[]})"));
            });
        auto result = run(cli, {"--network", "SEARCH", "--port", std::to_string(port),
                             "--request-id", "11", "--query", "hello world", "--mode", "and",
                             "--top-k", "3", "--summary-window", "200", "--summary-context", "20"});
        peer.join();
        CHECK(result.code == 0);
        CHECK(result.out == "{\"results\":[]}\n");
        CHECK(result.err.empty());
    }

    // 5. SUGGEST：normalize-key 与 top-k
    {
        std::thread peer;
        const auto port =
            serve_once(peer, [](int client) {
                const auto request = read_request(client);
                CHECK(request.type == 4);
                CHECK(request.id == 1);
                CHECK(request.body == R"({"key":"Hello","normalize_key":true,"top_k":5})");
                send_all(client, wire(0x8004, 0, 1, R"({"results":[]})"));
            });
        auto result = run(cli, {"--network", "SUGGEST", "--port", std::to_string(port),
                             "--key", "Hello", "--top-k", "5", "--normalize-key"});
        peer.join();
        CHECK(result.code == 0);
        CHECK(result.out == "{\"results\":[]}\n");
        CHECK(result.err.empty());
    }

    // 6. 远端有效 ERROR_RESPONSE：退出 5，诊断写 stderr
    {
        std::thread peer;
        const auto port =
            serve_once(peer, [](int client) {
                const auto request = read_request(client);
                CHECK(request.type == 1);
                send_all(client,
                    wire(0xffff, 1, request.id, R"({"message":"invalid request"})"));
            });
        auto result = run(cli, {"--network", "PING", "--port", std::to_string(port)});
        peer.join();
        CHECK(result.code == 5);
        CHECK(result.out.empty());
        CHECK(result.err
            == "cli.remote status=1: {\"message\":\"invalid request\"}\n");
    }

    // 7. 对端来不及响应就关闭：传输失败退出 1
    {
        std::thread peer;
        const auto port =
            serve_once(peer, [](int client) {
                (void)read_request(client);
            });
        auto result = run(cli, {"--network", "PING", "--port", std::to_string(port)});
        peer.join();
        CHECK(result.code == 1);
        CHECK(result.out.empty());
        CHECK(result.err.find("client.eof") != std::string::npos);
    }

    std::cout << "ok\n";
    return 0;
}
