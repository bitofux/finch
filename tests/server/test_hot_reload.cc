/*
 * PROJECT : FINCH
 * FILE    : test_hot_reload.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-28
 * BRIEF   : 热加载端到端测试：真实 indexer、server 与网络请求
 */

#include "../support/check.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <poll.h>
#include <set>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <variant>
#include <vector>

#include <finch/protocol/client.hpp>

using finch::protocol::ClientConfig;
using finch::protocol::Frame;
using finch::protocol::MessageType;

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


void write_file(const fs::path &path, const std::string &text) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << text;
    output.close();
    CHECK(static_cast<bool>(output));
}

// 同一组参数建库；docs 为 {文件名, 文本}
void build(const fs::path &indexer,
    const fs::path &root,
    const fs::path &snapshots,
    int version,
    const std::vector<std::pair<std::string, std::string>> &docs,
    const std::string &dedup) {
    const auto input = root / ("docs-v" + std::to_string(version));
    fs::create_directories(input);
    for (const auto &[name, text] : docs) {
        write_file(input / name, text);
    }
    const auto result = run(indexer,
        {"--output", snapshots.string(), "--version", std::to_string(version),
            "--build-version", "hot-v" + std::to_string(version), "--input", input.string(),
            "--dedup-distance", dedup, "--base-url", "http://h/docs/"});
    CHECK(result.code == 0);
}

// 经真实网络发送一次 SEARCH，返回响应 Body；失败返回空串
std::string search(std::uint16_t port, const std::string &query) {
    ClientConfig config;
    config.port = port;
    config.timeout_ms = 10000;
    const Frame request{MessageType::search_request, 0, 1,
        "{\"query\":\"" + query + "\",\"top_k\":5}"};
    auto response = finch::protocol::exchange(config, request);
    if (!response || response.value().message_type != MessageType::search_response) {
        return {};
    }
    return response.value().body;
}

bool has(const std::string &body, const std::string &needle) {
    return body.find(needle) != std::string::npos;
}

std::size_t count_events(const fs::path &log, const std::string &event, const std::string &code) {
    std::ifstream input(log, std::ios::binary);
    std::string line;
    std::size_t total = 0;
    while (std::getline(input, line)) {
        if (has(line, "\"event\":\"" + event + "\"")
            && (code.empty() || has(line, "\"code\":\"" + code + "\""))) {
            ++total;
        }
    }
    return total;
}

} // namespace

int main() {
    TempDir temp;
    fs::permissions(temp.root, fs::perms::owner_all, fs::perm_options::replace);
    const auto bin = fs::read_symlink("/proc/self/exe").parent_path();
    const auto server = bin / "finch-server";
    const auto indexer = bin / "finch-indexer";

    // 准备三个版本：2 比 1 多一篇 beacon；3 与 2 内容相同但配置摘要不同
    const fs::path snapshots = temp.root / "snapshots";
    fs::create_directories(snapshots);
    const std::vector<std::pair<std::string, std::string>> common{
        {"river.txt", "lantern river story about a quiet harbor town and its boats\n"},
        {"forest.txt", "forest path through tall trees with moss and soft light\n"}};
    auto extended = common;
    extended.emplace_back(
        "tower.txt", "beacon tower above the cliffs guiding every ship home safely\n");
    build(indexer, temp.root, snapshots, 1, common, "3");
    build(indexer, temp.root, snapshots, 2, extended, "3");
    build(indexer, temp.root, snapshots, 3, extended, "2");

    const auto control = temp.root / "VERSION";
    const auto log = temp.root / "server.jsonl";
    const auto set_control = [&](const std::string &text) {
        // 先写临时文件再 rename，保证信号到达时读到完整内容
        const auto staging = temp.root / "VERSION.tmp";
        write_file(staging, text);
        fs::rename(staging, control);
    };
    set_control("1\n");

    Child child = start(server,
        {"--snapshot", snapshots.string(), "--version", "1", "--version-file", control.string(),
            "--log-file", log.string(), "--log-level", "info", "--port", "0", "--workers", "2",
            "--cache-capacity", "16"});
    std::string line;
    CHECK(read_line(child.out, line, 10000));
    CHECK(line.rfind("PORT ", 0) == 0);
    const auto port = static_cast<std::uint16_t>(std::stoi(line.substr(5)));

    // 写控制文件并发 SIGUSR1，等待指定事件多出一条
    const auto reload = [&](const std::string *text, const std::string &event,
                            const std::string &code) {
        const auto before = count_events(log, event, code);
        if (text != nullptr) {
            set_control(*text);
        } else {
            fs::remove(control);
        }
        CHECK(::kill(child.pid, SIGUSR1) == 0);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (count_events(log, event, code) <= before) {
            CHECK(std::chrono::steady_clock::now() < deadline);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    };
    const auto reload_text = [&](const std::string &text, const std::string &event,
                                 const std::string &code = {}) { reload(&text, event, code); };

    // 1. 初始 v1：没有 beacon；缓存预热后同一查询逐字节相同
    const auto empty = search(port, "beacon");
    CHECK(has(empty, "\"snapshot_version\":\"1\"") && has(empty, "\"results\":[]"));
    const auto body_v1 = search(port, "lantern");
    CHECK(has(body_v1, "\"snapshot_version\":\"1\"") && !has(body_v1, "\"results\":[]"));
    CHECK(search(port, "lantern") == body_v1);

    // 2. 切换到 v2：新文档可查，缓存不返回旧版本 Body
    reload_text("2\n", "reload_published");
    const auto v2 = search(port, "beacon");
    CHECK(has(v2, "\"snapshot_version\":\"2\"") && !has(v2, "\"results\":[]"));
    const auto body_v2 = search(port, "lantern");
    CHECK(has(body_v2, "\"snapshot_version\":\"2\"") && body_v2 != body_v1);

    // 3. 回退到 v1：内容恢复，且与最初响应逐字节相同
    reload_text("1", "reload_published");
    CHECK(has(search(port, "beacon"), "\"results\":[]"));
    CHECK(search(port, "lantern") == body_v1);

    // 4. 各类失败都保留 v1，服务照常响应并写日志
    const auto still_v1 = [&] {
        const auto body = search(port, "beacon");
        CHECK(has(body, "\"snapshot_version\":\"1\""));
        CHECK(::kill(child.pid, 0) == 0);
    };
    reload_text("99\n", "reload_failed", "reload_load");
    still_v1();
    reload_text("abc\n", "reload_failed", "reload_file");
    still_v1();
    reload_text("01\n", "reload_failed", "reload_file");
    still_v1();
    reload_text("", "reload_failed", "reload_file");
    still_v1();
    reload(nullptr, "reload_failed", "reload_file");
    still_v1();
    reload_text("3\n", "reload_failed", "reload_incompatible");
    still_v1();
    reload_text("1\n", "reload_unchanged");
    still_v1();

    // 5. 失败后仍可切换；切换期间并发查询不出错且只看到已知版本
    {
        std::atomic<bool> stop{false};
        std::atomic<int> problems{0};
        std::mutex guard;
        std::set<std::string> versions;
        std::vector<std::thread> workers;
        for (int i = 0; i < 4; ++i) {
            workers.emplace_back([&] {
                while (!stop.load()) {
                    const auto body = search(port, "lantern");
                    const bool v1 = has(body, "\"snapshot_version\":\"1\"");
                    const bool v2 = has(body, "\"snapshot_version\":\"2\"");
                    if (!v1 && !v2) {
                        ++problems;
                        return;
                    }
                    std::lock_guard<std::mutex> lock(guard);
                    versions.insert(v1 ? "1" : "2");
                }
            });
        }
        for (const char *target : {"2\n", "1\n", "2\n"}) {
            reload_text(target, "reload_published");
        }
        stop.store(true);
        for (auto &worker : workers) {
            worker.join();
        }
        CHECK(problems.load() == 0);
        CHECK(!versions.empty());
        CHECK(has(search(port, "beacon"), "\"snapshot_version\":\"2\""));
    }

    // 6. 发布日志带版本号；SIGTERM 后正常退出
    CHECK(count_events(log, "reload_published", "") == 5);
    CHECK(count_events(log, "reload_started", "") == 7); // 5 次发布 + 版本 99 + 不相容的 3
    CHECK(count_events(log, "reload_failed", "") == 6);
    CHECK(count_events(log, "server_failed", "") == 0);
    CHECK(::kill(child.pid, SIGTERM) == 0);
    std::string rest;
    std::string err;
    CHECK(finish(child, rest, err) == 0);
    CHECK(has(line + rest, "\"active\":0"));
    CHECK(err.empty());

    std::cout << "ok\n";
    return 0;
}
