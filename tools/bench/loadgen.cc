/*
 * PROJECT : FINCH
 * FILE    : loadgen.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 闭环负载发生器：TCP 长连接 / TCP 短连接 / 经网关 HTTP
 */

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <map>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <variant>
#include <vector>

#include <finch/io/buffer.hpp>
#include <finch/io/unique_fd.hpp>
#include <finch/protocol/client.hpp>
#include <finch/protocol/frame_codec.hpp>
#include <finch/protocol/frame_decoder.hpp>

namespace {

using Clock = std::chrono::steady_clock;
using finch::io::UniqueFd;
namespace protocol = finch::protocol;

/**
 * 命令行配置。
 */
struct Options final {
    std::string mode;            // tcp（长连接）/ tcp-new（每请求新建）/ http（经网关）
    std::uint16_t port = 0;      // 目标端口，回环地址
    std::uint16_t reference = 0; // 取参考响应用的 finch-server 端口
    unsigned concurrency = 1;    // 闭环线程数，每线程一次在途
    double seconds = 5;          // 计量时长
    std::string queries;         // 每行一个查询词的 UTF-8 文件
    std::uint64_t max_requests = 0; // 窗口内请求总数上限，0 为不限（限制短连接数量用）
};

/**
 * 一条查询的预编码请求与期望响应。
 */
struct Query final {
    std::string body;     // SEARCH 请求 JSON
    std::string http;     // 等价的 HTTP 请求字节
    std::string expected; // 参考响应 Body，逐字节比对
};

/**
 * 单个线程的计量结果。
 */
struct Sample final {
    std::vector<std::uint32_t> latencies_us; // 只含成功请求
    std::uint64_t errors = 0;                // 失败或内容不符
    std::map<std::string, std::uint64_t> error_kinds; // 按原因分类
};

UniqueFd connect_loopback(std::uint16_t port) {
    UniqueFd fd(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0));
    if (!fd) return {};
    const timeval timeout{5, 0};
    (void)::setsockopt(fd.get(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    (void)::setsockopt(fd.get(), SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    const int on = 1;
    (void)::setsockopt(fd.get(), IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    if (::connect(fd.get(), reinterpret_cast<const sockaddr *>(&address), sizeof address) != 0) return {};
    return fd;
}

bool send_all(int fd, const std::string &bytes) {
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto sent = ::send(fd, bytes.data() + offset, bytes.size() - offset, MSG_NOSIGNAL);
        if (sent <= 0) return false;
        offset += static_cast<std::size_t>(sent);
    }
    return true;
}

// 长连接：同一 socket 上发一帧、收一帧
bool tcp_persistent(int fd, finch::io::Buffer &input, const Query &query, std::uint64_t id, std::string &why) {
    why = "tcp.exchange";
    const protocol::Frame request{protocol::MessageType::search_request, 0, id, query.body};
    const auto wire = protocol::encode_frame(request, protocol::ReceiveRole::server);
    const auto *bytes = std::get_if<std::string>(&wire);
    if (bytes == nullptr || !send_all(fd, *bytes)) return false;
    char chunk[65536];
    for (;;) {
        const auto decoded = protocol::decode_next(input, protocol::ReceiveRole::client);
        if (const auto *frame = std::get_if<protocol::Frame>(&decoded)) {
            return frame->request_id == id && frame->message_type == protocol::MessageType::search_response
                   && frame->body == query.expected;
        }
        if (std::holds_alternative<protocol::DecodeError>(decoded)) return false;
        const auto got = ::recv(fd, chunk, sizeof chunk, 0);
        if (got <= 0 || !input.append({chunk, static_cast<std::size_t>(got)})) return false;
    }
}

// 短连接：与网关访问后端使用同一个 exchange
bool tcp_new(std::uint16_t port, const Query &query, std::uint64_t id, std::string &why,
    std::string *out = nullptr) {
    protocol::ClientConfig config;
    config.port = port;
    const auto reply =
        protocol::exchange(config, {protocol::MessageType::search_request, 0, id, query.body});
    if (!reply) {
        why = reply.error().context + ": " + reply.error().message;
        return false;
    }
    why = "response.mismatch";
    if (reply.value().message_type != protocol::MessageType::search_response) return false;
    if (out != nullptr) {
        *out = reply.value().body;
        return true;
    }
    return reply.value().body == query.expected;
}

bool http_new(std::uint16_t port, const Query &query, std::string &why) {
    const auto fd = connect_loopback(port);
    if (!fd) {
        why = "http.connect errno=" + std::to_string(errno);
        return false;
    }
    if (!send_all(fd.get(), query.http)) {
        why = "http.send errno=" + std::to_string(errno);
        return false;
    }
    std::string response;
    char chunk[65536];
    for (;;) {
        const auto got = ::recv(fd.get(), chunk, sizeof chunk, 0);
        if (got < 0) {
            why = "http.recv errno=" + std::to_string(errno);
            return false;
        }
        if (got == 0) break;
        response.append(chunk, static_cast<std::size_t>(got));
    }
    const auto split = response.find("\r\n\r\n");
    if (response.rfind("HTTP/1.1 200 ", 0) != 0 || split == std::string::npos) {
        why = "http.status " + response.substr(0, 12);
        return false;
    }
    why = "response.mismatch";
    return response.compare(split + 4, std::string::npos, query.expected) == 0;
}

std::string percent_encode(const std::string &text) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : text) {
        out += '%';
        out += hex[c >> 4];
        out += hex[c & 15];
    }
    return out;
}

Options parse(int argc, char **argv) {
    Options options;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string name = argv[i];
        const std::string value = argv[i + 1];
        if (name == "--mode") options.mode = value;
        else if (name == "--port") options.port = static_cast<std::uint16_t>(std::stoul(value));
        else if (name == "--reference-port") options.reference = static_cast<std::uint16_t>(std::stoul(value));
        else if (name == "--concurrency") options.concurrency = static_cast<unsigned>(std::stoul(value));
        else if (name == "--seconds") options.seconds = std::stod(value);
        else if (name == "--queries") options.queries = value;
        else if (name == "--max-requests") options.max_requests = std::stoull(value);
        else throw std::invalid_argument("未知选项 " + name);
    }
    if ((options.mode != "tcp" && options.mode != "tcp-new" && options.mode != "http") || !options.port
        || !options.reference || options.concurrency < 1 || options.concurrency > 256
        || !(options.seconds > 0 && options.seconds <= 600) || options.queries.empty()) {
        throw std::invalid_argument(
            "用法: finch-loadgen --mode tcp|tcp-new|http --port N --reference-port N "
            "--queries 文件 [--concurrency 1..256] [--seconds S] [--max-requests N]");
    }
    return options;
}

// 读查询词，向 finch-server 取参考响应（同时预热缓存）
std::vector<Query> prepare(const Options &options) {
    std::ifstream input(options.queries);
    std::vector<Query> queries;
    std::string line;
    while (std::getline(input, line)) {
        if (line.empty()) continue;
        Query query;
        query.body = nlohmann::json{{"query", line}, {"top_k", 10}}.dump();
        query.http = "GET /api/search?q=" + percent_encode(line) + "&top_k=10 HTTP/1.1\r\nHost: bench\r\n\r\n";
        std::string why;
        if (!tcp_new(options.reference, query, 1, why, &query.expected)) {
            throw std::runtime_error("取参考响应失败: " + line + " " + why);
        }
        queries.push_back(std::move(query));
    }
    if (queries.empty()) throw std::runtime_error("查询文件为空");
    return queries;
}

void worker(const Options &options, const std::vector<Query> &queries, unsigned index,
    const std::atomic<bool> &go, const std::atomic<bool> &stop, std::atomic<std::uint64_t> &issued,
    Sample &sample) {
    UniqueFd fd;
    finch::io::Buffer input(2 * 1048576);
    std::uint64_t id = 1;
    std::size_t next = index * 7; // 各线程错开起点
    while (!go.load()) std::this_thread::yield();
    while (!stop.load()) {
        if (options.max_requests != 0 && issued.fetch_add(1) >= options.max_requests) break;
        const auto &query = queries[next++ % queries.size()];
        const auto start = Clock::now();
        bool ok = false;
        std::string why = "tcp.connect";
        if (options.mode == "tcp") {
            if (!fd) {
                fd = connect_loopback(options.port);
                input.clear();
            }
            ok = fd && tcp_persistent(fd.get(), input, query, id, why);
            if (!ok) fd = UniqueFd();
        } else if (options.mode == "tcp-new") {
            ok = tcp_new(options.port, query, id, why);
        } else {
            ok = http_new(options.port, query, why);
        }
        ++id;
        if (ok) {
            sample.latencies_us.push_back(static_cast<std::uint32_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count()));
        } else {
            ++sample.errors;
            ++sample.error_kinds[why];
        }
    }
}

// nearest-rank 分位
std::uint32_t percentile(const std::vector<std::uint32_t> &sorted, unsigned p) {
    if (sorted.empty()) return 0;
    return sorted[(sorted.size() * p + 99) / 100 - 1];
}

} // namespace

int main(int argc, char **argv) {
    try {
        const auto options = parse(argc, argv);
        const auto queries = prepare(options);
        std::atomic<bool> go{false};
        std::atomic<bool> stop{false};
        std::atomic<std::uint64_t> issued{0};
        std::atomic<unsigned> running{options.concurrency};
        std::vector<Sample> samples(options.concurrency);
        std::vector<std::thread> threads;
        for (unsigned i = 0; i < options.concurrency; ++i) {
            threads.emplace_back([&, i] {
                worker(options, queries, i, go, stop, issued, samples[i]);
                --running;
            });
        }
        const auto begin = Clock::now();
        go = true;
        // 到时停止；达到请求上限时各线程提前结束
        const auto end = begin + std::chrono::duration_cast<Clock::duration>(
                                     std::chrono::duration<double>(options.seconds));
        while (running.load() != 0 && Clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        stop = true;
        for (auto &thread : threads) thread.join();
        const double elapsed = std::chrono::duration<double>(Clock::now() - begin).count();

        std::vector<std::uint32_t> all;
        std::uint64_t errors = 0;
        std::map<std::string, std::uint64_t> kinds;
        for (const auto &sample : samples) {
            all.insert(all.end(), sample.latencies_us.begin(), sample.latencies_us.end());
            errors += sample.errors;
            for (const auto &[kind, count] : sample.error_kinds) kinds[kind] += count;
        }
        std::sort(all.begin(), all.end());
        std::cout << nlohmann::json{{"requests", all.size()}, {"errors", errors}, {"seconds", elapsed},
                         {"qps", all.size() / elapsed}, {"p50_us", percentile(all, 50)},
                         {"p95_us", percentile(all, 95)}, {"p99_us", percentile(all, 99)},
                         {"error_kinds", kinds}}
                         .dump()
                  << '\n';
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
