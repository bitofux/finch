/*
 * PROJECT : FINCH
 * FILE    : frame_decoder.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 协议帧头校验与增量拆帧实现 
 */

#include <finch/protocol/frame_decoder.hpp>

#include <climits>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace finch::protocol {

namespace {

static_assert(CHAR_BIT == 8, "protocol requires eight-bit bytes");
static_assert(std::is_nothrow_move_constructible_v<DecodeResult>,
    "returning a prepared result must not throw after consuming input");
static_assert(std::numeric_limits<std::size_t>::max() >= frame_max_body_bytes + frame_header_bytes,
    "size_t must represent a maximum frame");

// 调用时已满24字节，偏移固定不越界；先转unsigned char避免有符号char扩展
std::uint64_t read_big_endian(
    std::string_view bytes, std::size_t offset, std::size_t width) noexcept {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < width; ++i) {
        value = (value << 8U) | static_cast<unsigned char>(bytes[offset + i]);
    }
    return value;
}

} // namespace

MessageDirection message_direction(MessageType type) noexcept {
    switch (type) {
        case MessageType::ping:
        case MessageType::server_info_request:
        case MessageType::search_request:
        case MessageType::suggest_request:
            return MessageDirection::request;
        case MessageType::pong:
        case MessageType::server_info_response:
        case MessageType::search_response:
        case MessageType::suggest_response:
        case MessageType::error_response:
            return MessageDirection::response;
        default:
            return MessageDirection::unknown;
    }
}

bool status_valid(MessageType type, std::uint16_t status) noexcept {
    return type == MessageType::error_response ? (status >= 1 && status <= 6) : status == 0;
}

std::optional<MessageType> response_type_for(MessageType request) noexcept {
    switch (request) {
        case MessageType::ping:
            return MessageType::pong;
        case MessageType::server_info_request:
            return MessageType::server_info_response;
        case MessageType::search_request:
            return MessageType::search_response;
        case MessageType::suggest_request:
            return MessageType::suggest_response;
        default:
            return std::nullopt;
    }
}

DecodeResult decode_next(finch::io::Buffer &input, ReceiveRole role, std::size_t max_body_bytes) {
    // 配置错误是调用者的编程错误，抛异常且不改变输入
    if (max_body_bytes < 2 || max_body_bytes > frame_max_body_bytes
        || (role != ReceiveRole::server && role != ReceiveRole::client)) {
        throw std::invalid_argument{"invalid frame decoder configuration"};
    }

    // 不足24字节：等待更多数据，不猜字段
    const auto bytes = input.readable_view();
    if (bytes.size() < frame_header_bytes) {
        return std::monostate{};
    }

    // 校验顺序决定多处损坏时的唯一拒绝原因；此阶段不等待Body也不分配
    if (bytes.substr(0, 4) != "FINC") {
        return DecodeError::magic;
    }
    if (static_cast<unsigned char>(bytes[4]) != 1) {
        return DecodeError::version;
    }
    if (static_cast<unsigned char>(bytes[5]) != frame_header_bytes) {
        return DecodeError::header_size;
    }
    const auto type = static_cast<MessageType>(read_big_endian(bytes, 6, 2));
    const auto direction = message_direction(type);
    if (direction == MessageDirection::unknown) {
        return DecodeError::message_type;
    }
    if (read_big_endian(bytes, 8, 2) != 0) {
        return DecodeError::flags;
    }
    const auto status = static_cast<std::uint16_t>(read_big_endian(bytes, 10, 2));
    if (!status_valid(type, status)) {
        return DecodeError::status;
    }

    // 长度先验后用：0xffffffff在此被拒，不会触发等待或分配
    const auto length = read_big_endian(bytes, 12, 4);
    if (length < 2 || length > max_body_bytes) {
        return DecodeError::body_length;
    }
    const auto id = read_big_endian(bytes, 16, 8);
    if (id == 0) {
        return DecodeError::request_id;
    }
    if ((direction == MessageDirection::request) != (role == ReceiveRole::server)) {
        return DecodeError::direction;
    }

    // length已不超过1MiB，静态断言保证size_t加法不回绕
    const auto total = frame_header_bytes + static_cast<std::size_t>(length);
    if (total > input.max_bytes()) {
        return DecodeError::buffer_limit;
    }
    if (bytes.size() < total) {
        return std::monostate{};
    }

    // 先复制Body并构造结果，成功后才消费；复制抛bad_alloc时Buffer原样保留
    DecodeResult result{Frame{type,
        status,
        id,
        std::string{bytes.substr(frame_header_bytes, static_cast<std::size_t>(length))}}};
    (void)input.consume(total);
    return result;
}

} // namespace finch::protocol
