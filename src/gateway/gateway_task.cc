/*
 * PROJECT : FINCH
 * FILE    : gateway_task.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关单连接处理实现
 */

#include <finch/gateway/gateway_task.hpp>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <poll.h>
#include <sys/socket.h>
#include <string_view>
#include <utility>

#include <finch/gateway/http_request.hpp>
#include <finch/io/socket_ops.hpp>
#include <finch/protocol/client.hpp>
#include <finch/protocol/frame_decoder.hpp>

namespace finch::gateway {

namespace {

using Clock = std::chrono::steady_clock;

std::uint64_t micros_since(Clock::time_point start) noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
}

// 等待 fd 就绪到 end；就绪返回 true，超时或 poll 出错返回 false
bool wait_until(int fd, short events, Clock::time_point end) noexcept {
    for (;;) {
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count();
        if (remaining <= 0) return false;
        pollfd item{fd, events, 0};
        const int result = ::poll(&item, 1, static_cast<int>(std::min<long long>(remaining + 1, 60000)));
        if (result < 0 && errno == EINTR) continue;
        if (result < 0) return false;
        if (result > 0) return true; // HUP/ERR 也交回实际 I/O 判断
    }
}

enum class ReadResult { complete, too_large, timeout, closed };

// 读到完整请求头；head 为头部字节（含结尾空行），多余字节丢弃
ReadResult read_head(int fd, Clock::time_point end, std::string &head) {
    std::string buffer;
    char chunk[2048];
    for (;;) {
        std::size_t bytes = 0;
        switch (scan_head(buffer, bytes)) {
            case HeadScan::complete:
                head.assign(buffer, 0, bytes);
                return ReadResult::complete;
            case HeadScan::too_large:
                return ReadResult::too_large;
            case HeadScan::incomplete:
                break;
        }
        const auto result = io::receive_some(fd, chunk, sizeof chunk);
        if (result.state == io::IoState::progress) {
            buffer.append(chunk, result.bytes);
        } else if (result.state == io::IoState::would_block) {
            if (!wait_until(fd, POLLIN, end)) return ReadResult::timeout;
        } else if (result.state != io::IoState::interrupted) {
            return ReadResult::closed; // eof 或 error
        }
        if (Clock::now() >= end) return ReadResult::timeout;
    }
}

// 写完整个响应；超时或出错返回 false
bool write_all(int fd, std::string_view bytes, Clock::time_point end) {
    while (!bytes.empty()) {
        const auto result = io::send_some(fd, bytes);
        if (result.state == io::IoState::progress) {
            bytes.remove_prefix(result.bytes);
        } else if (result.state == io::IoState::would_block) {
            if (!wait_until(fd, POLLOUT, end)) return false;
        } else if (result.state != io::IoState::interrupted) {
            return false;
        }
        if (!bytes.empty() && Clock::now() >= end) return false;
    }
    return true;
}

// 关闭写端并尽力排空对端残留输入（不等待），避免未读数据让 close 触发 RST 而丢掉响应
void finish(int fd) noexcept {
    (void)::shutdown(fd, SHUT_WR);
    char sink[2048];
    for (int i = 0; i < 16; ++i) {
        const auto result = io::receive_some(fd, sink, sizeof sink);
        if (result.state != io::IoState::progress) break;
    }
}

std::string make_request_id(GatewayContext &context) {
    char text[32];
    std::snprintf(text, sizeof text, "gw-%016llx",
        static_cast<unsigned long long>(context.next_request_seq.fetch_add(1)));
    return text;
}

std::uint64_t query_text_bytes(const HttpRequest &request) {
    for (const auto &item : request.query) {
        if (item.first == "q" || item.first == "key") return item.second.size();
    }
    return 0;
}

// 把已确定的响应写出并填写记录；返回是否写成功
void respond(int fd, AccessRecord &record, HttpResponse response, const GatewayConfig &config,
    Outcome success_outcome) {
    response.request_id = record.request_id;
    const auto end = Clock::now() + std::chrono::milliseconds(config.write_timeout_ms);
    record.status = response.status;
    if (write_all(fd, format_response(response), end)) {
        record.outcome = success_outcome;
        finish(fd);
    } else {
        record.outcome = Outcome::write_failed;
    }
}

HttpResponse error_response(int status) {
    return HttpResponse{status, error_body(status), {}};
}

void handle(int fd, GatewayContext &context, AccessRecord &record) {
    const auto &config = context.config;
    // 1. 读请求头
    std::string head;
    const auto read_end = Clock::now() + std::chrono::milliseconds(config.read_timeout_ms);
    switch (read_head(fd, read_end, head)) {
        case ReadResult::closed:
            record.outcome = Outcome::client_closed;
            return;
        case ReadResult::timeout:
            record.request_id = make_request_id(context);
            respond(fd, record, error_response(408), config, Outcome::read_timeout);
            return;
        case ReadResult::too_large:
            record.request_id = make_request_id(context);
            respond(fd, record, error_response(431), config, Outcome::rejected);
            return;
        case ReadResult::complete:
            break;
    }
    // 2. 解析
    auto parsed = parse_http_request(head);
    if (!parsed) {
        record.request_id = make_request_id(context);
        respond(fd, record, error_response(reject_status(parsed.error().context)), config,
            Outcome::rejected);
        return;
    }
    const auto &request = parsed.value();
    record.path = request.path;
    record.request_id = request.request_id.empty() ? make_request_id(context) : request.request_id;
    record.query_bytes = query_text_bytes(request);

    // 3. 路由翻译
    auto translated = translate_request(request);
    if (!translated) {
        respond(fd, record, error_response(translate_reject_status(translated.error().context)),
            config, Outcome::rejected);
        return;
    }
    if (translated.value().route == Route::health) {
        respond(fd, record, HttpResponse{200, R"({"status":"ok"})", {}}, config, Outcome::ok);
        return;
    }

    // 4. 访问后端
    protocol::Frame frame{translated.value().message_type, 0, 0, std::move(translated.value().body)};
    frame.request_id = context.next_frame_id.fetch_add(1);
    record.frame_id = frame.request_id;
    protocol::ClientConfig client;
    client.host = config.backend_host;
    client.port = config.backend_port;
    client.timeout_ms = config.backend_timeout_ms;
    const auto backend_start = Clock::now();
    auto reply = protocol::exchange(client, frame);
    record.backend_us = micros_since(backend_start);
    if (!reply) {
        respond(fd, record, error_response(client_error_status(reply.error().context)), config,
            Outcome::backend_error);
    } else if (reply.value().message_type == protocol::MessageType::error_response) {
        respond(fd, record, error_response(backend_error_status(reply.value().status)), config,
            Outcome::backend_error);
    } else {
        respond(fd, record, HttpResponse{200, std::move(reply.value().body), {}}, config, Outcome::ok);
    }
}

} // namespace

AccessRecord reject_overloaded(io::UniqueFd client, GatewayContext &context) noexcept {
    const auto start = Clock::now();
    AccessRecord record;
    record.outcome = Outcome::overloaded;
    try {
        record.request_id = make_request_id(context);
        auto response = error_response(503);
        response.request_id = record.request_id;
        const auto bytes = format_response(response);
        const auto sent = io::send_some(client.get(), bytes);
        if (sent.state == io::IoState::progress && sent.bytes == bytes.size()) {
            record.status = 503;
            finish(client.get());
        }
    } catch (...) {
    }
    record.total_us = micros_since(start);
    return record;
}

AccessRecord serve_connection(io::UniqueFd client, GatewayContext &context) noexcept {
    if (context.stopping.load()) {
        return reject_overloaded(std::move(client), context);
    }
    const auto start = Clock::now();
    AccessRecord record;
    try {
        handle(client.get(), context, record);
    } catch (...) {
        // 任何异常按 500 处理；响应尚未写出时才尝试回复
        try {
            if (record.status == 0) {
                if (record.request_id.empty()) record.request_id = make_request_id(context);
                respond(client.get(), record, error_response(500), context.config, Outcome::rejected);
            }
        } catch (...) {
        }
    }
    record.total_us = micros_since(start);
    return record;
}

void GatewayTask::execute() {
    auto record = serve_connection(std::move(client_), context_);
    if (context_.on_access) {
        context_.on_access(record);
    }
}

} // namespace finch::gateway
