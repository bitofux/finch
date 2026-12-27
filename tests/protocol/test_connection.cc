/*
 * PROJECT : FINCH
 * FILE    : test_connection.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

#include <finch/io/unique_fd.hpp>
#include <finch/protocol/connection.hpp>

using finch::io::UniqueFd;
using namespace finch::protocol;

namespace {

// 从低位用除法/余数填大端字段，与生产代码方向独立
void put(std::string &bytes, std::size_t offset, std::size_t width, std::uint64_t value) {
    for (std::size_t i = width; i != 0; --i) {
        bytes[offset + i - 1] = static_cast<char>(value % 256);
        value /= 256;
    }
}

std::string wire(
    std::uint16_t type, std::uint16_t status, std::uint64_t id, const std::string &body) {
    std::string bytes = "FINC";
    bytes.resize(24, '\0');
    bytes[4] = 1;
    bytes[5] = 24;
    put(bytes, 6, 2, type);
    put(bytes, 10, 2, status);
    put(bytes, 12, 4, body.size());
    put(bytes, 16, 8, id);
    return bytes + body;
}

void make_pair(int pair[2]) {
    CHECK(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, pair) == 0);
}

void send_all(int fd, const std::string &bytes) {
    CHECK(::send(fd, bytes.data(), bytes.size(), 0) == static_cast<ssize_t>(bytes.size()));
}

} // namespace

int main() {
    // 1. 非法配置抛异常且不接管fd
    {
        int pair[2];
        make_pair(pair);
        UniqueFd owned{pair[0]};
        bool threw = false;
        try {
            Connection bad{std::move(owned), 1};
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        CHECK(threw && owned.get() == pair[0]);
        ::close(pair[1]);
    }

    // 2. 完整PING：交付、门禁、响应入队、排空与解除
    {
        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        Connection conn{UniqueFd{pair[1]}};
        CHECK(conn.get() == pair[1]);
        CHECK(!conn.request_pending() && conn.output_bytes() == 0 && !conn.needs_write());

        const unsigned char golden[] = {'F',
            'I',
            'N',
            'C',
            1,
            0x18,
            0,
            1,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            2,
            1,
            2,
            3,
            4,
            5,
            6,
            7,
            8,
            '{',
            '}'};
        CHECK(::send(peer.get(), golden, sizeof golden, 0) == static_cast<ssize_t>(sizeof golden));

        const auto read = conn.read_request();
        CHECK(read.stop == ReadStop::request && read.request.has_value());
        CHECK(read.request->message_type == MessageType::ping);
        CHECK(read.request->request_id == 0x0102030405060708ULL);
        CHECK(read.request->body == "{}");
        CHECK(!read.body_error && !read.header_error);
        CHECK(read.attempts == 1 && read.bytes == sizeof golden);
        CHECK(conn.request_pending());

        // 门禁期间再次读取不解码、不recv
        const auto gated = conn.read_request();
        CHECK(gated.stop == ReadStop::request_pending && gated.attempts == 0 && gated.bytes == 0);

        // 错ID拒绝；正确PONG入队且只能入队一次
        CHECK(conn.queue_response(Frame{MessageType::pong, 0, 99, "{}"}).stop
              == QueueStop::request_mismatch);
        CHECK(conn.queue_response(Frame{MessageType::pong, 0, 0x0102030405060708ULL, "{}"}).stop
              == QueueStop::queued);
        CHECK(conn.output_bytes() == sizeof golden && conn.needs_write());
        CHECK(conn.queue_response(Frame{MessageType::pong, 0, 0x0102030405060708ULL, "{}"}).stop
              == QueueStop::response_pending);

        // 排空：对端收到PONG，但门禁不自动解除
        const auto flushed = conn.flush_output();
        CHECK(flushed.stop == WriteStop::drained && flushed.bytes == sizeof golden);
        CHECK(conn.output_bytes() == 0 && !conn.needs_write());
        unsigned char received[26] = {};
        CHECK(::recv(peer.get(), received, sizeof received, 0)
              == static_cast<ssize_t>(sizeof received));
        const unsigned char pong[] = {'F',
            'I',
            'N',
            'C',
            1,
            0x18,
            0x80,
            1,
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            2,
            1,
            2,
            3,
            4,
            5,
            6,
            7,
            8,
            '{',
            '}'};
        CHECK(std::memcmp(received, pong, sizeof received) == 0);
        CHECK(conn.request_pending());
        CHECK(conn.finish_request());
        CHECK(!conn.request_pending());
        CHECK(!conn.finish_request());
    }

    // 3. 半帧等待、预算与完整后交付
    {
        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        Connection conn{UniqueFd{pair[1]}};

        const auto bad_budget = conn.read_request(0, 4); // 预算非法时不recv
        CHECK(bad_budget.stop == ReadStop::invalid_budget && bad_budget.error.value() == EINVAL);
        CHECK(bad_budget.attempts == 0);

        const auto frame = wire(3, 0, 7, "{\"q\":\"x\"}");
        CHECK(::send(peer.get(), frame.data(), 10, 0) == 10);
        const auto half = conn.read_request();
        CHECK(half.stop == ReadStop::would_block && !half.request.has_value());
        CHECK(conn.buffered_bytes() == 10);
        send_all(peer.get(), frame.substr(10));
        const auto full = conn.read_request();
        CHECK(full.stop == ReadStop::request && full.request.has_value());
        CHECK(full.request->message_type == MessageType::search_request);
        CHECK(full.request->body == "{\"q\":\"x\"}");

        // 成功响应类型必须对应，PONG不能当SEARCH响应
        CHECK(conn.queue_response(Frame{MessageType::pong, 0, 7, "{}"}).stop
              == QueueStop::request_mismatch);
        CHECK(conn.queue_response(Frame{MessageType::search_response, 0, 7, "{}"}).stop
              == QueueStop::queued);
        CHECK(conn.flush_output(0, 1).stop == WriteStop::invalid_budget);
        CHECK(conn.flush_output().stop == WriteStop::drained);
        CHECK(conn.finish_request());
    }

    // 4. Body拒绝只能关联错误响应
    {
        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        Connection conn{UniqueFd{pair[1]}};
        send_all(peer.get(), wire(3, 0, 8, "[]"));
        const auto read = conn.read_request();
        CHECK(read.stop == ReadStop::request && read.body_error.has_value());
        CHECK(*read.body_error == ProtocolError::json_object);
        CHECK(conn.queue_response(Frame{MessageType::search_response, 0, 8, "{}"}).stop
              == QueueStop::request_mismatch);
        CHECK(conn.queue_response(
                      Frame{MessageType::error_response, 1, 8, R"({"message":"invalid request"})"})
                  .stop
              == QueueStop::queued);
        CHECK(conn.flush_output().stop == WriteStop::drained);
        CHECK(conn.finish_request());
    }

    // 5. 输出硬限：超限拒绝且门禁保持，可换更小的错误响应
    {
        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        Connection conn{UniqueFd{pair[1]}, frame_max_body_bytes, 0, OutputWatermarks{32, 48, 60}};
        send_all(peer.get(), wire(3, 0, 11, "{}"));
        CHECK(conn.read_request().stop == ReadStop::request);
        const std::string big = "{\"items\":[\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"]}";
        CHECK(conn.queue_response(Frame{MessageType::search_response, 0, 11, big}).stop
              == QueueStop::output_limit);
        CHECK(conn.output_bytes() == 0 && conn.request_pending());
        CHECK(conn.queue_response(
                      Frame{MessageType::error_response, 4, 11, R"({"message":"internal error"})"})
                  .stop
              == QueueStop::queued);
        CHECK(conn.flush_output().stop == WriteStop::drained);
        CHECK(conn.finish_request());
    }

    // 6. 显式关闭：后续无I/O
    {
        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        Connection conn{UniqueFd{pair[1]}};
        CHECK(!conn.close());
        CHECK(conn.get() == -1);
        CHECK(conn.read_request().stop == ReadStop::closed);
        CHECK(!conn.close());
        CHECK(conn.flush_output().stop == WriteStop::closed);
        CHECK(!conn.finish_request());
    }

    std::cout << "ok\n";
    return 0;
}
