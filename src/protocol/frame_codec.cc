/*
 * PROJECT : FINCH
 * FILE    : frame_codec.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 帧编码、Body准入与统一响应构造实现 
 */
#include <finch/protocol/frame_codec.hpp>

#include <stdexcept>

#include <nlohmann/json.hpp>
#include <utf8.h>

namespace finch::protocol {

namespace {

void check_configuration(ReceiveRole receiver, std::size_t limit) {
    if ((receiver != ReceiveRole::server && receiver != ReceiveRole::client) || limit < 2
        || limit > frame_max_body_bytes) {
        throw std::invalid_argument{"invalid frame codec configuration"};
    }
}

// 按固定顺序检查头部字段：类型 → status → 长度 → id → 方向
std::optional<ProtocolError> check_header(
    const Frame &frame, ReceiveRole receiver, std::size_t limit) {
    check_configuration(receiver, limit);
    const auto direction = message_direction(frame.message_type);
    if (direction == MessageDirection::unknown) {
        return ProtocolError::message_type;
    }
    if (!status_valid(frame.message_type, frame.status)) {
        return ProtocolError::status;
    }
    if (frame.body.size() < 2 || frame.body.size() > limit) {
        return ProtocolError::body_length;
    }
    if (frame.request_id == 0) {
        return ProtocolError::request_id;
    }
    if ((direction == MessageDirection::request) != (receiver == ReceiveRole::server)) {
        return ProtocolError::direction;
    }
    return std::nullopt;
}

// SAX只记录嵌套深度与根类别，不构建DOM；超过64层立即停止解析
struct BodySax final : nlohmann::json_sax<nlohmann::json> {
    std::size_t depth = 0;    // 当前容器嵌套层数
    bool object_root = false; // 根值是否为对象
    bool too_deep = false;    // 是否因超过深度上限而中止

    bool null() override {
        return true;
    }

    bool boolean(bool) override {
        return true;
    }

    bool number_integer(number_integer_t) override {
        return true;
    }

    bool number_unsigned(number_unsigned_t) override {
        return true;
    }

    bool number_float(number_float_t, const string_t &) override {
        return true;
    }

    bool string(string_t &) override {
        return true;
    }

    bool binary(binary_t &) override {
        return false;
    }

    bool start_object(std::size_t) override {
        if (depth == 0) {
            object_root = true;
        }
        return enter();
    }

    bool key(string_t &) override {
        return true;
    }

    bool end_object() override {
        --depth;
        return true;
    }

    bool start_array(std::size_t) override {
        return enter();
    }

    bool end_array() override {
        --depth;
        return true;
    }

    bool parse_error(
        std::size_t, const std::string &, const nlohmann::detail::exception &) override {
        return false;
    }

    bool enter() {
        if (depth == frame_max_json_depth) {
            too_deep = true;
            return false;
        }
        ++depth;
        return true;
    }
};

// Body准入：UTF-8 → NUL/BOM → JSON语法与深度 → 根为对象 → 心跳为{}
std::optional<ProtocolError> check_body(MessageType type, std::string_view body) {
    if (!utf8::is_valid(body.begin(), body.end())) {
        return ProtocolError::utf8;
    }
    // 库把原始NUL当作输入结束，必须先拒绝，避免{}之后隐藏未解析字节；转义的\u0000不受影响
    if (body.find('\0') != std::string_view::npos) {
        return ProtocolError::json;
    }
    // 库允许UTF-8 BOM，但线上JSON只允许语法空白
    if (body.substr(0, 3) == "\xef\xbb\xbf") {
        return ProtocolError::json;
    }
    BodySax sax;
    if (!nlohmann::json::sax_parse(body.begin(), body.end(), &sax)) {
        return sax.too_deep ? ProtocolError::json_depth : ProtocolError::json;
    }
    if (!sax.object_root) {
        return ProtocolError::json_object;
    }
    if ((type == MessageType::ping || type == MessageType::pong) && body != "{}") {
        return ProtocolError::heartbeat;
    }
    return std::nullopt;
}

// 按固定偏移逐字节写大端；调用前字段与长度已受检
void write_big_endian(
    std::string &bytes, std::size_t offset, std::size_t width, std::uint64_t value) {
    for (std::size_t i = 0; i < width; ++i) {
        const auto shift = static_cast<unsigned int>((width - i - 1) * 8);
        bytes[offset + i] = static_cast<char>((value >> shift) & 0xffU);
    }
}

} // namespace

std::optional<ProtocolError> validate_frame(
    const Frame &frame, ReceiveRole receiver, std::size_t max_body_bytes) {
    if (auto error = check_header(frame, receiver, max_body_bytes)) {
        return error;
    }
    return check_body(frame.message_type, frame.body);
}

EncodeResult encode_frame(const Frame &frame, ReceiveRole receiver, std::size_t max_body_bytes) {
    if (auto error = validate_frame(frame, receiver, max_body_bytes)) {
        return *error;
    }
    // 验证通过后才分配；Body不超过1MiB，总长不会回绕
    std::string bytes(frame_header_bytes + frame.body.size(), '\0');
    bytes.replace(0, 4, "FINC");
    bytes[4] = 1;
    bytes[5] = 24;
    write_big_endian(bytes, 6, 2, static_cast<std::uint16_t>(frame.message_type));
    write_big_endian(bytes, 10, 2, frame.status);
    write_big_endian(bytes, 12, 4, frame.body.size());
    write_big_endian(bytes, 16, 8, frame.request_id);
    bytes.replace(frame_header_bytes, frame.body.size(), frame.body);
    return bytes;
}

ResponseResult make_response(
    const Frame &request, std::string_view body, std::size_t max_body_bytes) {
    // 先完整验证请求，并映射出对应响应类型
    if (auto error = validate_frame(request, ReceiveRole::server, max_body_bytes)) {
        return *error;
    }
    const auto response = response_type_for(request.message_type);
    if (!response) {
        return ProtocolError::direction;
    }
    const auto type = *response;

    // 响应Body也先验证再复制，避免为非法内容分配
    if (body.size() < 2 || body.size() > max_body_bytes) {
        return ProtocolError::body_length;
    }
    if (auto error = check_body(type, body)) {
        return *error;
    }
    return Frame{type, 0, request.request_id, std::string{body}};
}

ResponseResult make_error_response(
    const Frame &request, ErrorStatus status, std::size_t max_body_bytes) {
    // 只检查头部字段，不检查请求Body：Body非法正是要回错误的场景
    if (auto error = check_header(request, ReceiveRole::server, max_body_bytes)) {
        return *error;
    }
    std::string_view body;
    switch (status) {
        case ErrorStatus::invalid_request:
            body = R"({"message":"invalid request"})";
            break;
        case ErrorStatus::overloaded:
            body = R"({"message":"overloaded"})";
            break;
        case ErrorStatus::stopping:
            body = R"({"message":"stopping"})";
            break;
        case ErrorStatus::internal_error:
            body = R"({"message":"internal error"})";
            break;
        case ErrorStatus::deadline_exceeded:
            body = R"({"message":"deadline exceeded"})";
            break;
        case ErrorStatus::resource_limit:
            body = R"({"message":"resource limit"})";
            break;
        default:
            return ProtocolError::status;
    }
    if (body.size() > max_body_bytes) {
        return ProtocolError::body_length;
    }
    return Frame{MessageType::error_response,
        static_cast<std::uint16_t>(status),
        request.request_id,
        std::string{body}};
}

} // namespace finch::protocol
