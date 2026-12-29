/*
 * PROJECT : FINCH
 * FILE    : test_gateway_process.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : indexer + server + gateway 进程级端到端测试
 */

#include "../support/check.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <netinet/in.h>
#include <poll.h>
#include <sstream>
#include <string>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include <finch/io/unique_fd.hpp>

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using finch::io::UniqueFd;

// ASan 下装载 jieba 词典要数分钟，该构建改用 english 分词并跳过中文断言
#if defined(__SANITIZE_ADDRESS__)
constexpr bool use_jieba = false;
#else
constexpr bool use_jieba = true;
#endif

void pause_ms(int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

struct TempDir final {
    fs::path root;
    TempDir() {
        char pattern[] = "/tmp/finch-gateway-process-XXXXXX";
        CHECK(::mkdtemp(pattern) != nullptr);
        root = pattern;
    }
    ~TempDir() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

// 子进程：stdout 走管道，stderr 写文件；测试进程死亡时内核杀掉子进程
struct Process final {
    pid_t pid = -1;
    UniqueFd out;

    Process(const fs::path &program, const std::vector<std::string> &args, const fs::path &err) {
        int pipe_fds[2];
        CHECK(::pipe2(pipe_fds, O_CLOEXEC) == 0);
        std::vector<std::string> owned{program.string()};
        owned.insert(owned.end(), args.begin(), args.end());
        std::vector<char *> argv;
        for (auto &value : owned) argv.push_back(value.data());
        argv.push_back(nullptr);
        const pid_t parent = ::getpid();
        pid = ::fork();
        CHECK(pid >= 0);
        if (pid == 0) {
            (void)::prctl(PR_SET_PDEATHSIG, SIGKILL);
            if (::getppid() != parent) ::_exit(126);
            const int log = ::open(err.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600);
            (void)::dup2(pipe_fds[1], STDOUT_FILENO);
            (void)::dup2(log, STDERR_FILENO);
            ::execv(argv[0], argv.data());
            ::_exit(127);
        }
        ::close(pipe_fds[1]);
        out = UniqueFd(pipe_fds[0]);
    }
    Process(const Process &) = delete;
    ~Process() {
        if (pid > 0) {
            (void)::kill(pid, SIGKILL);
            (void)::waitpid(pid, nullptr, 0);
        }
    }

    void signal(int number) const {
        CHECK(::kill(pid, number) == 0);
    }

    // 等待退出并返回退出码；被信号结束返回 -1
    int wait_exit() {
        const auto end = Clock::now() + std::chrono::seconds(20);
        int status = 0;
        for (;;) {
            const pid_t result = ::waitpid(pid, &status, WNOHANG);
            if (result == pid) break;
            CHECK(result == 0 && Clock::now() < end);
            pause_ms(10);
        }
        pid = -1;
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }

    // 读取启动行 "PORT <n>"
    std::uint16_t port() const {
        std::string line;
        const auto end = Clock::now() + std::chrono::seconds(20);
        while (line.empty() || line.back() != '\n') {
            pollfd item{out.get(), POLLIN, 0};
            CHECK(Clock::now() < end);
            if (::poll(&item, 1, 100) <= 0) continue;
            char byte = 0;
            CHECK(::read(out.get(), &byte, 1) == 1);
            line.push_back(byte);
        }
        CHECK(line.rfind("PORT ", 0) == 0);
        return static_cast<std::uint16_t>(std::stoi(line.substr(5)));
    }
};

sockaddr_in loopback(std::uint16_t port) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    return address;
}

UniqueFd try_connect(std::uint16_t port) {
    UniqueFd fd(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0));
    CHECK(static_cast<bool>(fd));
    const timeval timeout{15, 0};
    CHECK(::setsockopt(fd.get(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) == 0);
    CHECK(::setsockopt(fd.get(), SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout) == 0);
    const auto address = loopback(port);
    if (::connect(fd.get(), reinterpret_cast<const sockaddr *>(&address), sizeof address) != 0) {
        return {};
    }
    return fd;
}

UniqueFd connect_to(std::uint16_t port) {
    auto fd = try_connect(port);
    CHECK(static_cast<bool>(fd));
    return fd;
}

void send_all(int fd, const std::string &bytes) {
    CHECK(::send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(bytes.size()));
}

struct Response final {
    int status = 0;
    std::string head;
    std::string body;
};

// 读到对端关闭
Response receive(int fd) {
    std::string all;
    char buffer[4096];
    for (;;) {
        const auto got = ::recv(fd, buffer, sizeof buffer, 0);
        if (got < 0 && errno == EINTR) continue;
        CHECK(got >= 0);
        if (got == 0) break;
        all.append(buffer, static_cast<std::size_t>(got));
    }
    const auto split = all.find("\r\n\r\n");
    CHECK(all.rfind("HTTP/1.1 ", 0) == 0 && split != std::string::npos);
    return {std::stoi(all.substr(9, 3)), all.substr(0, split + 2), all.substr(split + 4)};
}

Response http(std::uint16_t port, const std::string &target, const std::string &headers = "",
    const std::string &method = "GET") {
    auto fd = connect_to(port);
    send_all(fd.get(), method + " " + target + " HTTP/1.1\r\nHost: t\r\n" + headers + "\r\n");
    return receive(fd.get());
}

bool contains(const std::string &text, const std::string &part) {
    return text.find(part) != std::string::npos;
}

void eventually(const std::function<bool()> &condition) {
    const auto end = Clock::now() + std::chrono::seconds(10);
    while (!condition()) {
        CHECK(Clock::now() < end);
        pause_ms(50);
    }
}

void write_file(const fs::path &path, const std::string &text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
    file.close();
    CHECK(bool(file));
}

std::string read_file(const fs::path &path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

} // namespace

int main() {
    TempDir temp;
    const auto bin = fs::read_symlink("/proc/self/exe").parent_path();
    const auto indexer = bin / "finch-indexer";
    const auto server_bin = bin / "finch-server";
    const auto gateway_bin = bin / "finch-gateway";
    const auto dict = bin / "_deps/cppjieba-src/dict";
    const auto words = (dict / "jieba.dict.utf8").string();
    const auto model = (dict / "hmm_model.utf8").string();
    const auto err = temp.root / "stderr.log";

    const auto corpus = temp.root / "corpus";
    const auto snapshots = temp.root / "snapshots";
    fs::create_directories(corpus);
    fs::create_directories(snapshots);
    write_file(corpus / "a.txt", "alpha walrus swims in the cold ocean\n");
    write_file(corpus / "中 文.txt", "北京大学的图书馆收藏了很多书籍\n");
    write_file(corpus / "c.txt", "unrelated notes about compilers and linkers\n");

    const auto build = [&](const std::string &version) {
        std::vector<std::string> args{"--output", snapshots.string(), "--version", version,
            "--build-version", "e2e", "--input", corpus.string(), "--base-url", "http://h/docs/",
            "--tokenizer", use_jieba ? "cppjieba" : "english"};
        if (use_jieba) {
            args.insert(args.end(), {"--cppjieba-dictionary", words, "--cppjieba-model", model});
        }
        Process process(indexer, args, err);
        CHECK(process.wait_exit() == 0);
    };
    build("1");

    // 1. 参数错误退出 2
    {
        Process missing(gateway_bin, {}, err);
        CHECK(missing.wait_exit() == 2);
        Process exposed(gateway_bin, {"--backend-port", "1", "--listen-address", "0.0.0.0"}, err);
        CHECK(exposed.wait_exit() == 2);
    }

    const auto control = temp.root / "version";
    write_file(control, "1\n");
    const auto server_args = [&](const std::string &version, std::uint16_t port) {
        std::vector<std::string> args{"--snapshot", snapshots.string(), "--version", version,
            "--version-file", control.string(), "--tokenizer", use_jieba ? "cppjieba" : "english",
            "--log-level", "off", "--port", std::to_string(port), "--reuse-address", "on"};
        if (use_jieba) {
            args.insert(args.end(), {"--dictionary", words, "--model", model});
        }
        return args;
    };
    auto server = std::make_unique<Process>(server_bin, server_args("1", 0), err);
    const auto backend = server->port();

    const auto access = temp.root / "access.log";
    Process gateway(gateway_bin,
        {"--backend-port", std::to_string(backend), "--backend-timeout-ms", "1000", "--log-file",
            access.string()},
        err);
    const auto port = gateway.port();

    // 2. 正常链路：中英文搜索、链接、推荐、请求号
    {
        CHECK(http(port, "/healthz").status == 200);
        const auto info = http(port, "/api/info");
        CHECK(info.status == 200 && contains(info.body, R"("snapshot_version":"1")"));
        const auto english = http(port, "/api/search?q=walrus", "X-Request-Id: e2e-rid\r\n");
        CHECK(english.status == 200);
        CHECK(contains(english.body, R"("url":"http://h/docs/a.txt")"));
        CHECK(contains(english.body, "<mark>walrus</mark>"));
        CHECK(contains(english.head, "X-Request-Id: e2e-rid\r\n"));
        if (use_jieba) {
            const auto chinese = http(port, "/api/search?q=%E5%9B%BE%E4%B9%A6%E9%A6%86"); // 图书馆
            CHECK(chinese.status == 200);
            CHECK(contains(chinese.body, R"("url":"http://h/docs/%E4%B8%AD%20%E6%96%87.txt")"));
            CHECK(contains(chinese.body, "<mark>图书馆</mark>"));
        }
        const auto suggest = http(port, "/api/suggest?key=walru");
        CHECK(suggest.status == 200 && contains(suggest.body, R"("term":"walrus")"));
    }

    // 3. 请求错误
    CHECK(http(port, "/nope").status == 404);
    CHECK(http(port, "/api/search").status == 400);
    CHECK(http(port, "/api/search?q=walrus&top_k=0").status == 400); // 由后端校验范围
    CHECK(http(port, "/api/info", "", "POST").status == 405);

    // 4. 热加载穿透：网关不重启即见到新版本
    {
        write_file(corpus / "d.txt", "a narwhal joins the collection\n");
        build("2");
        CHECK(!contains(http(port, "/api/search?q=narwhal").body, "d.txt"));
        write_file(control, "2\n");
        server->signal(SIGUSR1);
        eventually([&] { return contains(http(port, "/api/info").body, R"("snapshot_version":"2")"); });
        CHECK(contains(http(port, "/api/search?q=narwhal").body, "http://h/docs/d.txt"));
    }

    // 5. 后端暂停 -> 504，恢复后 200
    server->signal(SIGSTOP);
    CHECK(http(port, "/api/info").status == 504);
    CHECK(http(port, "/healthz").status == 200);
    server->signal(SIGCONT);
    eventually([&] { return http(port, "/api/info").status == 200; });

    // 6. 后端宕机 -> 502，同端口重启后 200
    server.reset();
    CHECK(http(port, "/api/info").status == 502);
    server = std::make_unique<Process>(server_bin, server_args("2", backend), err);
    CHECK(server->port() == backend);
    CHECK(http(port, "/api/info").status == 200);

    // 7. 过载 -> 503，释放后恢复
    {
        Process small(gateway_bin,
            {"--backend-port", std::to_string(backend), "--workers", "1", "--queue-capacity", "1",
                "--read-timeout-ms", "10000", "--log-file", (temp.root / "small.log").string()},
            err);
        const auto small_port = small.port();
        auto busy = connect_to(small_port); // 占住唯一 worker
        pause_ms(300);
        auto queued = connect_to(small_port); // 占住唯一队列位
        pause_ms(200);
        auto rejected = connect_to(small_port); // 不发数据，避免被拒时的 RST
        const auto response = receive(rejected.get());
        CHECK(response.status == 503 && contains(response.head, "Retry-After: 1\r\n"));
        busy = UniqueFd();
        queued = UniqueFd();
        eventually([&] {
            auto fd = connect_to(small_port);
            const std::string request = "GET /healthz HTTP/1.1\r\n\r\n";
            (void)::send(fd.get(), request.data(), request.size(), MSG_NOSIGNAL);
            char head[12]{};
            return ::recv(fd.get(), head, sizeof head, MSG_WAITALL) == 12 &&
                   std::string(head + 9, 3) == "200";
        });
    }

    // 8. 优雅退出：处理中的做完（读超时 408），排队的 503，退出码 0
    {
        Process stopping(gateway_bin,
            {"--backend-port", std::to_string(backend), "--workers", "1", "--read-timeout-ms", "1500",
                "--log-file", (temp.root / "stop.log").string()},
            err);
        const auto stop_port = stopping.port();
        auto busy = connect_to(stop_port);
        pause_ms(300);
        auto queued = connect_to(stop_port);
        send_all(queued.get(), "GET /healthz HTTP/1.1\r\n\r\n");
        pause_ms(200);
        stopping.signal(SIGTERM);
        pause_ms(200);
        CHECK(!try_connect(stop_port)); // 监听已关闭
        CHECK(receive(busy.get()).status == 408);
        CHECK(receive(queued.get()).status == 503);
        CHECK(stopping.wait_exit() == 0);
    }

    // 9. 访问日志：逐行有请求号与状态，不含查询内容
    gateway.signal(SIGINT);
    CHECK(gateway.wait_exit() == 0);
    {
        const auto log = read_file(access);
        std::istringstream lines(log);
        std::string line;
        std::size_t count = 0;
        while (std::getline(lines, line)) {
            CHECK(contains(line, R"("request_id":")") && contains(line, R"("status":)"));
            ++count;
        }
        CHECK(count >= 17);
        CHECK(contains(log, R"("request_id":"e2e-rid")"));
        CHECK(!contains(log, "walrus") && !contains(log, "narwhal") && !contains(log, "图书馆"));
    }
    return 0;
}
