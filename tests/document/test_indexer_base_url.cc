/*
 * PROJECT : FINCH
 * FILE    : test_indexer_base_url.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : finch-indexer --base-url 进程级测试
 */

#include "../support/check.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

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


void write_file(const fs::path &path, const std::string &text) {
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << text;
    output.close();
    CHECK(static_cast<bool>(output));
}

bool has(const std::string &text, const std::string &needle) {
    return text.find(needle) != std::string::npos;
}

// 取响应里 config_sha256 字段的值
std::string config_sha(const std::string &json) {
    const std::string key = "\"config_sha256\":\"";
    const auto at = json.find(key);
    CHECK(at != std::string::npos);
    return json.substr(at + key.size(), 64);
}

} // namespace

int main() {
    TempDir temp;
    fs::permissions(temp.root, fs::perms::owner_all, fs::perm_options::replace);
    const auto bin = fs::read_symlink("/proc/self/exe").parent_path();
    const auto indexer = bin / "finch-indexer";
    const auto cli = bin / "finch-cli";

    const fs::path corpus = temp.root / "corpus";
    write_file(corpus / "sub" / "a b#c.txt", "lantern river story about a quiet harbor\n");
    write_file(corpus / "page.html",
        "<html><head><title>Beacon</title>"
        "<link rel=\"canonical\" href=\"https://example.invalid/page.html\"></head>"
        "<body><main><p>beacon tower above the cliffs</p></main></body></html>");

    const fs::path snapshots = temp.root / "snapshots";
    fs::create_directories(snapshots);
    fs::permissions(snapshots, fs::perms::owner_all, fs::perm_options::replace);

    const auto build = [&](int version, const std::vector<std::string> &extra) {
        std::vector<std::string> args{"--output", snapshots.string(), "--version",
            std::to_string(version), "--build-version", "url-" + std::to_string(version),
            "--input", corpus.string()};
        args.insert(args.end(), extra.begin(), extra.end());
        return run(indexer, args);
    };
    const auto search = [&](int version, const std::string &query) {
        const auto result = run(cli,
            {"SEARCH", "--snapshot", snapshots.string(), "--version", std::to_string(version),
                "--query", query});
        CHECK(result.code == 0);
        return result.out;
    };

    // 1. --base-url 必需；非法前缀同样以参数错误退出 2，且都不写快照
    CHECK(build(9, {}).code == 2);
    for (const char *bad : {"ftp://h/", "/docs", "http://", "http://h/a b"}) {
        CHECK(build(9, {"--base-url", bad}).code == 2);
    }
    CHECK(!fs::exists(snapshots / "9"));

    // 2. TXT 与 HTML 一律为“前缀 + 逐段编码的相对路径”，覆盖页面自带 canonical
    CHECK(build(2, {"--base-url", "http://h/docs"}).code == 0);
    CHECK(has(search(2, "lantern"), "\"url\":\"http://h/docs/sub/a%20b%23c.txt\""));
    const auto page = search(2, "beacon");
    CHECK(has(page, "\"url\":\"http://h/docs/page.html\""));
    CHECK(!has(page, "example.invalid"));

    // 4. 前缀带不带结尾斜杠等价；不同前缀的配置摘要不同（热加载时不相容）
    CHECK(build(3, {"--base-url", "http://h/docs/"}).code == 0);
    CHECK(config_sha(search(2, "lantern")) == config_sha(search(3, "lantern")));
    CHECK(build(4, {"--base-url", "http://other/docs/"}).code == 0);
    CHECK(config_sha(search(4, "lantern")) != config_sha(search(2, "lantern")));

    std::cout << "ok\n";
    return 0;
}
