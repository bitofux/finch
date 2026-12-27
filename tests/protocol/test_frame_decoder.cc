/*
 * PROJECT : FINCH
 * FILE    : test_frame_decoder.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 增量拆帧测试 
 */

#include "../support/check.hpp"

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

#include <finch/io/buffer.hpp>
#include <finch/protocol/frame_decoder.hpp>

using finch::io::Buffer;
using namespace finch::protocol;

namespace {

// 从低位用除法/余数填大端字段，与生产代码从高位左移读取的方向相互独立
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

// 新Buffer解码坏帧：得到预期拒绝原因，且字节未被消费
bool rejects(
    const std::string &bytes, DecodeError expected, ReceiveRole role = ReceiveRole::server) {
    Buffer buffer(2048);
    CHECK(buffer.append(bytes));
    const auto result = decode_next(buffer, role);
    const auto *error = std::get_if<DecodeError>(&result);
    return error != nullptr && *error == expected && buffer.readable_bytes() == bytes.size();
}

} // namespace

int main() {
    // 1. 手工黄金PING：不经过wire()，直接对照协议字节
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
    const std::string ping{reinterpret_cast<const char *>(golden), sizeof golden};
    CHECK(ping == wire(1, 0, 0x0102030405060708ULL, "{}"));

    const std::string body = "{\"q\":\"中文\"}";
    const auto search = wire(3, 0, 0xfedcba9876543210ULL, body);

    // 2. 每个切割点：前半段只等待不消费，补齐后得到完整帧
    for (std::size_t split = 0; split < search.size(); ++split) {
        Buffer buffer(search.size());
        CHECK(buffer.append(std::string_view{search}.substr(0, split)));
        CHECK(std::holds_alternative<std::monostate>(decode_next(buffer, ReceiveRole::server)));
        CHECK(buffer.readable_bytes() == split);
        CHECK(buffer.append(std::string_view{search}.substr(split)));
        const auto result = decode_next(buffer, ReceiveRole::server);
        const auto *frame = std::get_if<Frame>(&result);
        CHECK(frame != nullptr);
        CHECK(frame->message_type == MessageType::search_request);
        CHECK(frame->request_id == 0xfedcba9876543210ULL); // 高位request_id不被截断
        CHECK(frame->body == body);
        CHECK(buffer.readable_bytes() == 0);
    }

    // 3. 粘连：PING + SEARCH + 半个SEARCH，按序取出，半帧留在Buffer
    {
        Buffer buffer(4096);
        CHECK(buffer.append(ping + search + search.substr(0, 10)));
        const auto first = decode_next(buffer, ReceiveRole::server);
        CHECK(std::get<Frame>(first).message_type == MessageType::ping);
        const auto second = decode_next(buffer, ReceiveRole::server);
        CHECK(std::get<Frame>(second).message_type == MessageType::search_request);
        CHECK(std::holds_alternative<std::monostate>(decode_next(buffer, ReceiveRole::server)));
        CHECK(buffer.readable_bytes() == 10);
        buffer.clear();
        CHECK(std::get<Frame>(first).body == "{}"); // Frame拥有Body，不受Buffer影响
    }

    // 4. 帧头拒绝原因
    CHECK(rejects(ping, DecodeError::direction, ReceiveRole::client));
    CHECK(rejects(wire(0x8001, 0, 1, "{}"), DecodeError::direction)); // server收到PONG
    CHECK(rejects(wire(0x8005, 0, 1, "{}"), DecodeError::message_type));
    CHECK(rejects(wire(1, 1, 1, "{}"), DecodeError::status));
    CHECK(rejects(wire(0xffff, 0, 1, "{}"), DecodeError::status, ReceiveRole::client));
    CHECK(rejects(wire(1, 0, 0, "{}"), DecodeError::request_id));
    {
        auto bad = ping;
        bad[0] = 'x';
        CHECK(rejects(bad, DecodeError::magic));
        bad = ping;
        bad[4] = 2;
        CHECK(rejects(bad, DecodeError::version));
        bad = ping;
        bad[5] = 25;
        CHECK(rejects(bad, DecodeError::header_size));
        bad = ping;
        bad[9] = 1;
        CHECK(rejects(bad, DecodeError::flags));
    }

    // 5. 只有24字节头就能拒绝，不会去等4GiB的Body
    for (const std::uint64_t length : {0ULL, 1ULL, 1048577ULL, 0xffffffffULL}) {
        auto head = ping.substr(0, 24);
        put(head, 12, 4, length);
        CHECK(rejects(head, DecodeError::body_length));
    }

    // 6. 本地Body上限比协议上限更严
    {
        Buffer buffer(4096);
        CHECK(buffer.append(search));
        const auto result = decode_next(buffer, ReceiveRole::server, body.size() - 1);
        CHECK(std::get<DecodeError>(result) == DecodeError::body_length);
    }

    // 7. Buffer上限容不下合法帧：立即拒绝，而不是永远等待
    {
        Buffer buffer(24);
        CHECK(buffer.append(ping.substr(0, 24)));
        const auto result = decode_next(buffer, ReceiveRole::server);
        CHECK(std::get<DecodeError>(result) == DecodeError::buffer_limit);
    }

    // 8. Body不透明：本层不检查JSON
    {
        Buffer buffer(64);
        CHECK(buffer.append(wire(1, 0, 1, std::string("\0\xff", 2))));
        CHECK(std::get<Frame>(decode_next(buffer, ReceiveRole::server)).body.size() == 2);
    }

    // 9. 非法配置抛异常
    {
        Buffer buffer(64);
        bool threw = false;
        try {
            (void)decode_next(buffer, ReceiveRole::server, 1);
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        CHECK(threw);
    }

    // 10. 辅助函数
    CHECK(message_direction(MessageType::ping) == MessageDirection::request);
    CHECK(message_direction(MessageType::error_response) == MessageDirection::response);
    CHECK(message_direction(static_cast<MessageType>(0x8005)) == MessageDirection::unknown);
    CHECK(response_type_for(MessageType::search_request) == MessageType::search_response);
    CHECK(!response_type_for(MessageType::pong).has_value());
    CHECK(status_valid(MessageType::error_response, 6));
    CHECK(!status_valid(MessageType::error_response, 0));
    CHECK(!status_valid(MessageType::ping, 1));

    std::cout << "ok\n";
    return 0;
}
