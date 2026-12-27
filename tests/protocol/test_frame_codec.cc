/*
 * PROJECT : FINCH
 * FILE    : test_frame_codec.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 帧编码与Body准入测试 
 */

#include "../support/check.hpp"

#include <string>
#include <variant>

#include <finch/io/buffer.hpp>
#include <finch/protocol/frame_codec.hpp>

using finch::io::Buffer;
using namespace finch::protocol;

namespace {

// 请求类Frame：给定类型与Body，其余字段合法
Frame request(MessageType type, const std::string &body, std::uint64_t id = 7) {
    return Frame{type, 0, id, body};
}

// validate_frame的结果是否恰为预期错误
bool body_error(MessageType type, const std::string &body, ProtocolError expected) {
    const auto error = validate_frame(request(type, body), ReceiveRole::server);
    return error.has_value() && *error == expected;
}

} // namespace

int main() {
    // 1. 手工黄金PONG：关联号与Body保持，类型变为0x8001
    {
        const unsigned char golden[] = {'F',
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
        const std::string expected{reinterpret_cast<const char *>(golden), sizeof golden};
        const Frame pong{MessageType::pong, 0, 0x0102030405060708ULL, "{}"};
        const auto encoded = encode_frame(pong, ReceiveRole::client);
        CHECK(std::get<std::string>(encoded) == expected);

        // 编码后的字节能被F1.2的解码器取回
        Buffer buffer(64);
        CHECK(buffer.append(expected));
        const auto decoded = decode_next(buffer, ReceiveRole::client);
        const auto &frame = std::get<Frame>(decoded);
        CHECK(frame.message_type == MessageType::pong);
        CHECK(frame.request_id == 0x0102030405060708ULL);
        CHECK(frame.body == "{}");
    }

    // 2. Body准入：UTF-8、NUL、BOM、语法、根类型
    CHECK(!validate_frame(
        request(MessageType::search_request, "{\"q\":\"中文\"}"), ReceiveRole::server));
    CHECK(!validate_frame(request(MessageType::search_request, " {\"a\":\"\\u0000\"} "),
        ReceiveRole::server)); // 转义NUL与首尾空白合法
    CHECK(body_error(MessageType::search_request, "{\"q\":\"\xff\"}", ProtocolError::utf8));
    CHECK(body_error(MessageType::search_request, std::string("{}\0x", 4), ProtocolError::json));
    CHECK(body_error(MessageType::search_request, "\xef\xbb\xbf{}", ProtocolError::json));
    CHECK(body_error(MessageType::search_request, "{\"a\":", ProtocolError::json));
    CHECK(body_error(MessageType::search_request, "[1]", ProtocolError::json_object));
    CHECK(body_error(MessageType::search_request, "\"ab\"", ProtocolError::json_object));

    // 3. 嵌套深度：根对象算一层，64层合法，65层拒绝
    {
        const auto nested = [](std::size_t arrays) {
            return "{\"a\":" + std::string(arrays, '[') + std::string(arrays, ']') + "}";
        };
        CHECK(
            !validate_frame(request(MessageType::search_request, nested(63)), ReceiveRole::server));
        CHECK(body_error(MessageType::search_request, nested(64), ProtocolError::json_depth));
    }

    // 4. 心跳必须恰为{}
    CHECK(!validate_frame(request(MessageType::ping, "{}"), ReceiveRole::server));
    CHECK(body_error(MessageType::ping, "{ }", ProtocolError::heartbeat));
    CHECK(!validate_frame(request(MessageType::search_request, "{ }"), ReceiveRole::server));

    // 5. 字段与方向拒绝
    CHECK(*validate_frame(request(MessageType::ping, "{}"), ReceiveRole::client)
          == ProtocolError::direction);
    CHECK(*validate_frame(request(MessageType::ping, "{}", 0), ReceiveRole::server)
          == ProtocolError::request_id);
    CHECK(*validate_frame(request(MessageType::ping, "{"), ReceiveRole::server)
          == ProtocolError::body_length);
    CHECK(*validate_frame(Frame{MessageType::ping, 1, 1, "{}"}, ReceiveRole::server)
          == ProtocolError::status);
    CHECK(*validate_frame(request(MessageType::search_request, "{\"q\":1}"), ReceiveRole::server, 4)
          == ProtocolError::body_length); // 本地上限更严

    // 6. make_response：四种请求映射到对应响应，id原值回传
    {
        const MessageType requests[] = {MessageType::ping,
            MessageType::server_info_request,
            MessageType::search_request,
            MessageType::suggest_request};
        const MessageType responses[] = {MessageType::pong,
            MessageType::server_info_response,
            MessageType::search_response,
            MessageType::suggest_response};
        for (int i = 0; i < 4; ++i) {
            const auto result = make_response(request(requests[i], "{}", 99), "{}");
            const auto &frame = std::get<Frame>(result);
            CHECK(frame.message_type == responses[i]);
            CHECK(frame.status == 0);
            CHECK(frame.request_id == 99);
        }
        // 响应Body非法被拒；心跳响应必须是{}
        CHECK(std::get<ProtocolError>(
                  make_response(request(MessageType::search_request, "{}"), "[1]"))
              == ProtocolError::json_object);
        CHECK(std::get<ProtocolError>(make_response(request(MessageType::ping, "{}"), "{\"a\":1}"))
              == ProtocolError::heartbeat);
    }

    // 7. make_error_response：六种固定Body；请求Body非法也能回错误
    {
        const auto bad_body = request(MessageType::search_request, "not json", 5);
        const ErrorStatus statuses[] = {ErrorStatus::invalid_request,
            ErrorStatus::overloaded,
            ErrorStatus::stopping,
            ErrorStatus::internal_error,
            ErrorStatus::deadline_exceeded,
            ErrorStatus::resource_limit};
        const char *messages[] = {"{\"message\":\"invalid request\"}",
            "{\"message\":\"overloaded\"}",
            "{\"message\":\"stopping\"}",
            "{\"message\":\"internal error\"}",
            "{\"message\":\"deadline exceeded\"}",
            "{\"message\":\"resource limit\"}"};
        for (int i = 0; i < 6; ++i) {
            const auto result = make_error_response(bad_body, statuses[i]);
            const auto &frame = std::get<Frame>(result);
            CHECK(frame.message_type == MessageType::error_response);
            CHECK(frame.status == i + 1);
            CHECK(frame.request_id == 5);
            CHECK(frame.body == messages[i]);
            // 错误响应本身是合法的客户端接收帧
            CHECK(!validate_frame(frame, ReceiveRole::client));
        }
        CHECK(std::get<ProtocolError>(make_error_response(bad_body, static_cast<ErrorStatus>(9)))
              == ProtocolError::status);
        CHECK(std::get<ProtocolError>(
                  make_error_response(request(MessageType::ping, "{}", 0), ErrorStatus::overloaded))
              == ProtocolError::request_id);
    }

    // 8. 非法配置抛异常
    {
        bool threw = false;
        try {
            (void)validate_frame(request(MessageType::ping, "{}"), ReceiveRole::server, 1);
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        CHECK(threw);
    }

    std::cout << "ok\n";
    return 0;
}
