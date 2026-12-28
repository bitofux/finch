/*
 * PROJECT : FINCH
 * FILE    : test_server_process.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : finch-server 进程入口测试
 */

#include "../support/check.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include <finch/io/unique_fd.hpp>

namespace {
namespace fs = std::filesystem;

struct TempDir {
    fs::path root;

    TempDir() {
        char pattern[] = "/tmp/finch-server-process-XXXXXX";
        const char *made = ::mkdtemp(pattern);
        CHECK(made != nullptr);
        root = made;
    }

    ~TempDir() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

struct Child {
    pid_t pid = -1;
    int out = -1;
    int err = -1;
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
    argv.reserve(owned.size() + 1);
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

int finish(Child &child, std::string &out, std::string &err) {
    bool out_open = true;
    bool err_open = true;
    bool exited = false;
    int status = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (out_open || err_open || !exited) {
        if (std::chrono::steady_clock::now() > deadline) {
            (void)::kill(child.pid, SIGKILL);
            (void)::waitpid(child.pid, &status, 0);
            CHECK(false);
        }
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
        const int ready = count ? ::poll(fds, count, 20) : 0;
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
    child.out = -1;
    child.err = -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

struct RunResult {
    int code = -1;
    std::string out;
    std::string err;
};

RunResult run(const fs::path &program, const std::vector<std::string> &args) {
    Child child = start(program, args);
    RunResult result;
    result.code = finish(child, result.out, result.err);
    return result;
}

bool read_line(int fd, std::string &line, int timeout_ms) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (line.find('\n') == std::string::npos) {
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now())
                .count();
        if (remaining <= 0) {
            return false;
        }
        pollfd item{fd, POLLIN, 0};
        const int ready = ::poll(&item, 1, static_cast<int>(remaining));
        if (ready < 0 && errno == EINTR) {
            continue;
        }
        if (ready <= 0) {
            return false;
        }
        char byte = 0;
        const auto received = ::read(fd, &byte, 1);
        if (received <= 0) {
            return false;
        }
        line.push_back(byte);
    }
    return true;
}

void send_all(int fd, const std::string &bytes) {
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto sent = ::send(fd, bytes.data() + offset, bytes.size() - offset, 0);
        CHECK(sent > 0);
        offset += static_cast<std::size_t>(sent);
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

std::string ping_frame() {
    std::string bytes = "FINC";
    bytes.resize(24, '\0');
    bytes[4] = 1;                 // 协议版本
    bytes[5] = 24;                // 帧头字节数
    bytes[7] = 1;                 // PING 类型
    bytes[15] = 2;                // Body 长度 2
    bytes[23] = 1;                // request_id 1
    return bytes + "{}";
}

} // namespace

int main() {
    TempDir temp;
    const auto bin = fs::read_symlink("/proc/self/exe").parent_path();
    const auto server = bin / "finch-server";
    const auto indexer = bin / "finch-indexer";

    // 1. --help 与配置错误退出码
    {
        auto help = run(server, {"--help"});
        CHECK(help.code == 0);
        CHECK(help.out.find("用法：finch-server") != std::string::npos);
        CHECK(help.err.empty());

        auto missing = run(server, {});
        CHECK(missing.code == 2);
        CHECK(missing.out.empty());
        CHECK(missing.err.find("config.required") != std::string::npos);
    }

    // 2. 准备原创快照并运行服务
    const fs::path snapshots = temp.root / "snapshots";
    fs::create_directories(snapshots);
    auto indexed = run(indexer,
        {"--output", snapshots.string(), "--version", "42", "--build-version", "process-test",
            "--input", "tests/data", "--tokenizer", "english", "--base-url", "http://h/docs/"});
    CHECK(indexed.code == 0);

    const fs::path config = temp.root / "server.json";
    {
        std::ofstream file(config, std::ios::binary);
        file << R"({"schema_version":1,"snapshot":")" << snapshots.string()
             << R"(","version":"42","listen_address":"127.0.0.1","port":0,"workers":1,"log_level":"off"})";
        file.close();
        CHECK(bool(file));
    }

    // 3. run_ms 到期自动关闭并输出最终摘要
    {
        auto timed = run(server,
            {"--config", config.string(), "--log-level", "off", "--run-ms", "1"});
        CHECK(timed.code == 0);
        CHECK(timed.out.rfind("PORT ", 0) == 0);
        CHECK(timed.out.find("{\"accepted\":0,") != std::string::npos);
        CHECK(timed.err.empty());
    }

    // 4. PING 响应后由 SIGTERM 触发优雅关闭
    {
        Child child =
            start(server, {"--config", config.string(), "--log-level", "off"});
        std::string line;
        CHECK(read_line(child.out, line, 10000));
        CHECK(line.rfind("PORT ", 0) == 0);
        const auto port = static_cast<std::uint16_t>(std::stoi(line.substr(5)));
        CHECK(port != 0);

        finch::io::UniqueFd client{::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)};
        CHECK(client.get() >= 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        CHECK(::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr) == 1);
        CHECK(::connect(client.get(), reinterpret_cast<const sockaddr *>(&address),
                  sizeof(address))
              == 0);
        send_all(client.get(), ping_frame());
        const auto header = receive_exact(client.get(), 24);
        CHECK(static_cast<unsigned char>(header[6]) == 0x80 && header[7] == 1);
        CHECK(receive_exact(client.get(), 2) == "{}");
        CHECK(::kill(child.pid, SIGTERM) == 0);

        std::string rest;
        std::string err;
        CHECK(finish(child, rest, err) == 0);
        const auto output = line + rest;
        CHECK(output.find(
                  "\"accepted\":1,\"requests\":1,\"responses\":1,\"active\":0")
              != std::string::npos);
        CHECK(err.empty());
    }

    std::cout << "ok\n";
    return 0;
}
