/*
 * PROJECT : FINCH
 * FILE    : test_gateway_task.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关单连接处理测试（socketpair 客户端 + 回环假后端）
 */

#include "../support/check.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <fcntl.h>
#include <functional>
#include <memory>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include <finch/concurrency/worker_pool.hpp>
#include <finch/gateway/gateway_task.hpp>
#include <finch/io/unique_fd.hpp>
#include <finch/protocol/frame_codec.hpp>

using namespace finch::gateway;
using finch::io::UniqueFd;
using finch::protocol::MessageType;

namespace {

void put_be(std::string &bytes, std::size_t offset, std::size_t width, std::uint64_t value) {
    for (std::size_t i = width; i != 0; --i) {
        bytes[offset + i - 1] = static_cast<char>(value % 256);
        value /= 256;
    }
}

std::string wire(MessageType type, std::uint16_t status, std::uint64_t id, const std::string &body) {
    std::string bytes = "FINC";
    bytes.resize(24, '\0');
    bytes[4] = 1;
    bytes[5] = 24;
    put_be(bytes, 6, 2, static_cast<std::uint16_t>(type));
    put_be(bytes, 10, 2, status);
    put_be(bytes, 12, 4, body.size());
    put_be(bytes, 16, 8, id);
    return bytes + body;
}

void send_all(int fd, const std::string &bytes) {
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto sent = ::send(fd, bytes.data() + offset, bytes.size() - offset, MSG_NOSIGNAL);
        if (sent <= 0) return;
        offset += static_cast<std::size_t>(sent);
    }
}

bool receive_exact(int fd, std::string &bytes, std::size_t size) {
    bytes.assign(size, '\0');
    std::size_t offset = 0;
    while (offset < size) {
        const auto got = ::recv(fd, bytes.data() + offset, size - offset, 0);
        if (got <= 0) return false;
        offset += static_cast<std::size_t>(got);
    }
    return true;
}

// 假后端收到的一帧
struct Received final {
    std::uint16_t type = 0;
    std::uint64_t id = 0;
    std::string body;
};

// 一次性回环假后端：读一帧请求，交给 handler 回应
struct Backend final {
    std::thread thread;
    std::uint16_t port = 0;
    Received received;
    bool got = false;

    explicit Backend(std::function<void(int, const Received &)> handler) {
        const int listener = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        CHECK(listener >= 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        CHECK(::bind(listener, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0);
        socklen_t length = sizeof(address);
        CHECK(::getsockname(listener, reinterpret_cast<sockaddr *>(&address), &length) == 0);
        CHECK(::listen(listener, 4) == 0);
        port = ntohs(address.sin_port);
        thread = std::thread([this, listener, handler] {
            const int client = ::accept(listener, nullptr, nullptr);
            if (client >= 0) {
                std::string header;
                if (receive_exact(client, header, 24)) {
                    auto be = [&](std::size_t off, std::size_t width) {
                        std::uint64_t v = 0;
                        for (std::size_t i = 0; i < width; ++i) v = v * 256 + static_cast<unsigned char>(header[off + i]);
                        return v;
                    };
                    std::string body;
                    if (receive_exact(client, body, be(12, 4))) {
                        received = {static_cast<std::uint16_t>(be(6, 2)), be(16, 8), body};
                        got = true;
                        handler(client, received);
                    }
                }
                ::close(client);
            }
            ::close(listener);
        });
    }
    ~Backend() { thread.join(); }
};

// 一个未监听的本机端口，用来证明“没访问后端”或制造连接失败
std::uint16_t dead_port() {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(::bind(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0);
    socklen_t length = sizeof(address);
    CHECK(::getsockname(fd, reinterpret_cast<sockaddr *>(&address), &length) == 0);
    ::close(fd);
    return ntohs(address.sin_port);
}

// 客户端与网关侧的一对 socket；网关侧为非阻塞
struct Pair final {
    UniqueFd client;
    UniqueFd server;
    Pair() {
        int fds[2];
        CHECK(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) == 0);
        client = UniqueFd(fds[0]);
        server = UniqueFd(fds[1]);
        CHECK(::fcntl(server.get(), F_SETFL, O_NONBLOCK) == 0);
        timeval timeout{2, 0};
        CHECK(::setsockopt(client.get(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) == 0);
    }
};

// 读到对端关闭
std::string read_all(int fd) {
    std::string out;
    char buffer[4096];
    for (;;) {
        const auto got = ::recv(fd, buffer, sizeof buffer, 0);
        if (got <= 0) break;
        out.append(buffer, static_cast<std::size_t>(got));
    }
    return out;
}

int status_of(const std::string &response) {
    return response.size() >= 12 && response.rfind("HTTP/1.1 ", 0) == 0 ? std::stoi(response.substr(9, 3)) : 0;
}

std::string body_of(const std::string &response) {
    const auto pos = response.find("\r\n\r\n");
    return pos == std::string::npos ? std::string() : response.substr(pos + 4);
}

// 原地配置上下文（含原子变量，不可拷贝）
void configure(GatewayContext &context, std::uint16_t port) {
    context.config.backend_port = port;
    context.config.read_timeout_ms = 300;
    context.config.backend_timeout_ms = 1000;
    context.config.write_timeout_ms = 300;
}

struct Outcome2 final {
    AccessRecord record;
    std::string response;
};

// 发送 request 字节，运行网关，读回完整响应
Outcome2 run(GatewayContext &context, const std::string &request, bool close_client_first = false) {
    Pair pair;
    send_all(pair.client.get(), request);
    if (close_client_first) pair.client = UniqueFd();
    Outcome2 out;
    out.record = serve_connection(std::move(pair.server), context);
    if (pair.client) out.response = read_all(pair.client.get());
    return out;
}

std::string get(const std::string &target, const std::string &headers = "") {
    return "GET " + target + " HTTP/1.1\r\nHost: x\r\n" + headers + "\r\n";
}

} // namespace

int main() {
    // 1. 正常搜索：后端收到的帧类型/Body 正确，Body 透传，沿用客户端 X-Request-Id
    {
        const std::string payload = R"({"results":[{"title":"t"}],"total":1})";
        Backend backend([&](int fd, const Received &r) {
            send_all(fd, wire(MessageType::search_response, 0, r.id, payload));
        });
        GatewayContext context;
        configure(context, backend.port);
        auto out = run(context, get("/api/search?q=hello&top_k=3", "X-Request-Id: rid-7\r\n"));
        CHECK(status_of(out.response) == 200);
        CHECK(body_of(out.response) == payload);
        CHECK(out.response.find("X-Request-Id: rid-7\r\n") != std::string::npos);
        CHECK(backend.got && backend.received.type == static_cast<std::uint16_t>(MessageType::search_request));
        CHECK(backend.received.body == R"({"query":"hello","top_k":3})");
        CHECK(backend.received.id != 0 && out.record.frame_id == backend.received.id);
        CHECK(out.record.status == 200 && out.record.outcome == Outcome::ok);
        CHECK(out.record.request_id == "rid-7" && out.record.query_bytes == 5);
        CHECK(out.record.path == "/api/search" && out.record.backend_us > 0 && out.record.total_us > 0);
    }

    // 2. /healthz 不访问后端（端口无人监听）；未带 X-Request-Id 则生成 gw- 号
    {
        GatewayContext context;
        configure(context, dead_port());
        auto out = run(context, get("/healthz"));
        CHECK(status_of(out.response) == 200 && body_of(out.response) == R"({"status":"ok"})");
        CHECK(out.record.frame_id == 0 && out.record.backend_us == 0);
        CHECK(out.record.request_id.rfind("gw-", 0) == 0 && out.record.request_id.size() == 19);
        CHECK(out.response.find("X-Request-Id: " + out.record.request_id + "\r\n") != std::string::npos);
    }

    // 3. 后端 error_response：状态映射，Body 用网关自己的，不透传
    for (const auto &[wire_status, http] : {std::pair<int, int>{1, 400}, {2, 503}, {5, 504}, {6, 413}}) {
        Backend backend([&](int fd, const Received &r) {
            send_all(fd, wire(MessageType::error_response, static_cast<std::uint16_t>(wire_status), r.id,
                              R"({"message":"backend secret text"})"));
        });
        GatewayContext context;
        configure(context, backend.port);
        auto out = run(context, get("/api/suggest?key=ab"));
        CHECK(status_of(out.response) == http);
        CHECK(out.response.find("backend secret text") == std::string::npos);
        CHECK(out.record.outcome == Outcome::backend_error && out.record.status == http);
        CHECK((out.response.find("Retry-After: 1\r\n") != std::string::npos) == (http == 503));
    }

    // 4. 后端慢于期限 504；后端未监听 502；后端读完后断开 502
    {
        Backend slow([](int, const Received &) { std::this_thread::sleep_for(std::chrono::milliseconds(600)); });
        GatewayContext context;
        configure(context, slow.port);
        context.config.backend_timeout_ms = 150;
        auto out = run(context, get("/api/info"));
        CHECK(status_of(out.response) == 504 && out.record.outcome == Outcome::backend_error);
    }
    {
        GatewayContext context;
        configure(context, dead_port());
        CHECK(status_of(run(context, get("/api/info")).response) == 502);
    }
    {
        Backend closer([](int, const Received &) {});
        GatewayContext context;
        configure(context, closer.port);
        CHECK(status_of(run(context, get("/api/info")).response) == 502);
    }

    // 5. 网关自己拒绝：都不访问后端
    {
        GatewayContext context;
        configure(context, dead_port());
        struct Case { std::string request; int status; };
        const Case cases[] = {
            {"POST /api/search HTTP/1.1\r\n\r\n", 405},
            {"GET /api/search HTTP/2.0\r\n\r\n", 505},
            {get("/nope"), 404},
            {get("/api/search"), 400},
            {get("/api/search?q=x&bogus=1"), 400},
            {get("/api/search?q=%FF"), 400},
            {get("/api/info", "Content-Length: 3\r\n"), 400},
        };
        for (const auto &c : cases) {
            auto out = run(context, c.request);
            CHECK(status_of(out.response) == c.status);
            CHECK(out.record.outcome == Outcome::rejected && out.record.frame_id == 0);
        }
        // 头部超限
        auto big = run(context, "GET /a HTTP/1.1\r\nX: " + std::string(9000, 'a'));
        CHECK(status_of(big.response) == 431 && big.record.outcome == Outcome::rejected);
    }

    // 6. 读期限：半截请求头 → 408；提前关闭 → 不回响应
    {
        GatewayContext context;
        configure(context, dead_port());
        context.config.read_timeout_ms = 100;
        auto out = run(context, "GET /api/search?q=x HTTP/1.1\r\nHost");
        CHECK(status_of(out.response) == 408 && out.record.outcome == Outcome::read_timeout);
        CHECK(out.record.frame_id == 0);
        auto closed = run(context, "GET /api/search?q=x HT", true);
        CHECK(closed.record.outcome == Outcome::client_closed && closed.record.status == 0);
    }

    // 7. 写期限：客户端不读、响应很大 → write_failed，且调用在期限附近返回
    {
        const std::string big(1000000, 'x');
        Backend backend([&](int fd, const Received &r) {
            send_all(fd, wire(MessageType::search_response, 0, r.id, "{\"p\":\"" + big + "\"}"));
        });
        GatewayContext context;
        configure(context, backend.port);
        context.config.write_timeout_ms = 200;
        context.config.backend_timeout_ms = 120000; // ASan 下收取并校验 1 MB 响应很慢
        Pair pair;
        send_all(pair.client.get(), get("/api/search?q=x"));
        const auto start = std::chrono::steady_clock::now();
        auto record = serve_connection(std::move(pair.server), context);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        CHECK(record.outcome == Outcome::write_failed);
        // 只约束写阶段：总耗时减去访问后端的时间
        CHECK(elapsed - static_cast<long long>(record.backend_us / 1000) < 1500);
    }

    // 8. 作为 WorkerTask 在真实线程池中运行，回调收到每条记录
    {
        GatewayContext context;
        configure(context, dead_port());
        std::atomic<int> done{0};
        std::atomic<int> ok{0};
        context.on_access = [&](const AccessRecord &record) {
            ++done;
            if (record.outcome == Outcome::ok && record.status == 200) ++ok;
        };
        std::vector<std::unique_ptr<Pair>> pairs;
        {
            finch::concurrency::WorkerPool pool(2, 8);
            for (int i = 0; i < 4; ++i) {
                pairs.push_back(std::make_unique<Pair>());
                send_all(pairs.back()->client.get(), get("/healthz"));
                std::unique_ptr<finch::concurrency::WorkerTask> task =
                    std::make_unique<GatewayTask>(std::move(pairs.back()->server), context);
                CHECK(pool.try_submit(task) == finch::concurrency::TaskSubmitResult::accepted);
            }
            pool.join();
        }
        CHECK(done == 4 && ok == 4);
        for (auto &pair : pairs) CHECK(status_of(read_all(pair->client.get())) == 200);
    }
    // 9. 队列满与停止中：不读请求直接 503；停止中的任务不访问后端
    {
        GatewayContext context;
        configure(context, dead_port());
        Pair pair;
        auto record = reject_overloaded(std::move(pair.server), context);
        const auto response = read_all(pair.client.get());
        CHECK(status_of(response) == 503 && response.find("Retry-After: 1\r\n") != std::string::npos);
        CHECK(record.outcome == Outcome::overloaded && record.status == 503 && !record.request_id.empty());

        context.stopping = true;
        auto stopped = run(context, get("/api/info"));
        CHECK(status_of(stopped.response) == 503);
        CHECK(stopped.record.outcome == Outcome::overloaded && stopped.record.frame_id == 0);
    }
    return 0;
}
