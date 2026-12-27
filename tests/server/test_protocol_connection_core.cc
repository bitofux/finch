/*
 * PROJECT : FINCH
 * FILE    : test_protocol_connection_core.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 连接核心测试 
 */

#include "../support/check.hpp"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <variant>

#include <finch/base/connection_identity.hpp>
#include <finch/io/deadline_timer.hpp>
#include <finch/io/epoll_ops.hpp>
#include <finch/io/unique_fd.hpp>
#include <finch/protocol/frame_codec.hpp>
#include <finch/server/protocol_connection_config.hpp>
#include <finch/server/protocol_connection_core.hpp>
#include <finch/server/reactor_report.hpp>
#include <finch/server/search_job.hpp>
#include <finch/service/routed_payload.hpp>

using namespace finch::protocol;
using namespace finch::server;
using finch::base::ConnectionId;
using finch::concurrency::TaskSubmitResult;
using finch::io::UniqueFd;
using finch::service::RoutedCompletion;
using finch::service::RoutedSearchTask;

namespace {

void put(std::string &bytes, std::size_t offset, std::size_t width, std::uint64_t value) {
    for (std::size_t i = width; i != 0; --i) {
        bytes[offset + i - 1] = static_cast<char>(value % 256);
        value /= 256;
    }
}

std::uint64_t get_be(const std::string &bytes, std::size_t offset, std::size_t width) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < width; ++i) {
        value = value * 256 + static_cast<unsigned char>(bytes[offset + i]);
    }
    return value;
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
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto sent = ::send(fd, bytes.data() + offset, bytes.size() - offset, 0);
        CHECK(sent > 0);
        offset += static_cast<std::size_t>(sent);
    }
}

std::string receive_one(int fd) {
    char buffer[512] = {};
    const auto received = ::recv(fd, buffer, sizeof buffer, 0);
    CHECK(received > 0);
    return std::string{buffer, static_cast<std::size_t>(received)};
}

void expect_no_data(int fd) {
    char byte = 0;
    const auto received = ::recv(fd, &byte, 1, MSG_DONTWAIT);
    CHECK(received < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
}

void expect_closed(int fd) {
    char byte = 0;
    const auto received = ::recv(fd, &byte, 1, MSG_DONTWAIT);
    CHECK(received == 0 || (received < 0 && errno == ECONNRESET));
}

void dispatch_once(int epoll_fd, ProtocolConnectionCore &core) {
    epoll_event event{};
    CHECK(::epoll_wait(epoll_fd, &event, 1, 1000) == 1);
    core.dispatch(event.data.u64, event.events);
}

class FakeSubmitter final : public RoutedRequestSubmitter {
public:
    TaskSubmitResult result = TaskSubmitResult::accepted;
    std::unique_ptr<RoutedSearchTask> captured;

    TaskSubmitResult try_submit(std::unique_ptr<RoutedSearchTask> &source) override {
        if (result != TaskSubmitResult::accepted) {
            return result;
        }
        captured = std::move(source);
        return TaskSubmitResult::accepted;
    }
};

} // namespace

int main() {
    std::atomic<std::int64_t> drain_requested{0};

    // 1. PING：直接响应，缓存第二帧由 prepare_round 继续处理
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};

        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};

        ProtocolConnectionConfig config;
        config.max_connections = 2;
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd source{pair[1]};
        core.admit(source);
        CHECK(!source);
        CHECK(report.admitted == 1 && report.active == 1);

        send_all(peer.get(), wire(1, 0, 1, "{}") + wire(1, 0, 2, "{}"));
        dispatch_once(epoll_fd.get(), core);

        const auto first = receive_one(peer.get());
        CHECK(first.size() == 26);
        CHECK(get_be(first, 6, 2) == 0x8001);
        CHECK(get_be(first, 16, 8) == 1);
        CHECK(first.substr(24) == "{}");
        CHECK(report.requests == 1 && report.responses == 1);
        CHECK(report.request_types[0] == 1);

        CHECK(core.prepare_round());
        const auto second = receive_one(peer.get());
        CHECK(second.size() == 26);
        CHECK(get_be(second, 6, 2) == 0x8001);
        CHECK(get_be(second, 16, 8) == 2);
        CHECK(report.requests == 2 && report.responses == 2);

        core.observe_metrics();
        CHECK(report.io.received_bytes == 52);
        CHECK(report.io.sent_bytes == 52);

        core.close();
        CHECK(report.active == 0 && report.dropped == 1);
        CHECK(!report.cleanup_error && !report.first_connection_error);
    }

    // 2. SERVER_INFO：固定 JSON 与非法 Body
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};

        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};

        ProtocolConnectionConfig config;
        config.server_info_body = R"({"name":"finch"})";
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd source{pair[1]};
        core.admit(source);

        send_all(peer.get(), wire(2, 0, 5, "{}"));
        dispatch_once(epoll_fd.get(), core);
        const auto info = receive_one(peer.get());
        CHECK(get_be(info, 6, 2) == 0x8002);
        CHECK(get_be(info, 10, 2) == 0);
        CHECK(get_be(info, 16, 8) == 5);
        CHECK(info.substr(24) == R"({"name":"finch"})");
        CHECK(!core.prepare_round());

        send_all(peer.get(), wire(2, 0, 6, R"({"x":1})"));
        dispatch_once(epoll_fd.get(), core);
        const auto error = receive_one(peer.get());
        CHECK(get_be(error, 6, 2) == 0xffff);
        CHECK(get_be(error, 10, 2) == 1);
        CHECK(get_be(error, 16, 8) == 6);
        CHECK(error.substr(24) == R"({"message":"invalid request"})");
        CHECK(report.response_statuses[0] == 1);
        CHECK(report.response_statuses[1] == 1);

        core.close();
    }

    // 3. SEARCH：提交、Completion 应用与提交拒绝
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};

        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        FakeSubmitter submitter;
        ProtocolConnectionConfig config;
        config.max_connections = 1;
        config.request_submitter = &submitter;
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd source{pair[1]};
        core.admit(source);
        send_all(peer.get(), wire(3, 0, 7, R"({"query":"blue"})"));
        dispatch_once(epoll_fd.get(), core);

        CHECK(submitter.captured);
        CHECK(submitter.captured->route() == (ConnectionId{0, 0, 1}));
        CHECK(report.requests == 1 && report.responses == 0);
        expect_no_data(peer.get());
        CHECK(!core.prepare_round());

        auto built = RoutedCompletion::success(*submitter.captured, R"({"results":[]})");
        CHECK(std::holds_alternative<RoutedCompletion>(built));
        auto completion = std::get<RoutedCompletion>(std::move(built));
        core.complete(completion);

        const auto response = receive_one(peer.get());
        CHECK(get_be(response, 6, 2) == 0x8003);
        CHECK(get_be(response, 10, 2) == 0);
        CHECK(get_be(response, 16, 8) == 7);
        CHECK(response.substr(24) == R"({"results":[]})");
        CHECK(report.completion_received == 1);
        CHECK(report.completion_applied == 1);
        CHECK(report.completion_stale == 0);
        CHECK(report.completion_rejected == 0);
        CHECK(report.responses == 1);
        core.close();
    }

    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};

        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        FakeSubmitter submitter;
        submitter.result = TaskSubmitResult::full;
        ProtocolConnectionConfig config;
        config.max_connections = 1;
        config.request_submitter = &submitter;
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd source{pair[1]};
        core.admit(source);
        send_all(peer.get(), wire(4, 0, 8, R"({"key":"blue"})"));
        dispatch_once(epoll_fd.get(), core);

        CHECK(!submitter.captured);
        const auto response = receive_one(peer.get());
        CHECK(get_be(response, 6, 2) == 0xffff);
        CHECK(get_be(response, 10, 2) == 2);
        CHECK(get_be(response, 16, 8) == 8);
        CHECK(response.substr(24) == R"({"message":"overloaded"})");
        CHECK(report.response_statuses[2] == 1);
        CHECK(report.completion_received == 0);
        core.close();
    }

    // 4. 输出硬限：替换为固定 RESOURCE_LIMIT 错误响应
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};

        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        ProtocolConnectionConfig config;
        config.max_body_bytes = 256;
        config.output = finch::protocol::OutputWatermarks{32, 48, 60};
        config.server_info_body = R"({"name":"finch","description":"a long server info body"})";
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd source{pair[1]};
        core.admit(source);
        send_all(peer.get(), wire(2, 0, 9, "{}"));
        dispatch_once(epoll_fd.get(), core);

        const auto response = receive_one(peer.get());
        CHECK(get_be(response, 6, 2) == 0xffff);
        CHECK(get_be(response, 10, 2) == 6);
        CHECK(get_be(response, 16, 8) == 9);
        CHECK(response.substr(24) == R"({"message":"resource limit"})");
        CHECK(report.output_limit_rejections == 1);
        CHECK(report.output_limit_closes == 0);
        CHECK(report.response_statuses[6] == 1);
        CHECK(report.responses == 1);
        core.close();
    }

    // 5. 陈旧 Completion：连接关闭并复用槽位后不能命中新连接
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};

        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        FakeSubmitter submitter;
        ProtocolConnectionConfig config;
        config.max_connections = 1;
        config.request_submitter = &submitter;
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd first_source{pair[1]};
        core.admit(first_source);
        send_all(peer.get(), wire(3, 0, 10, R"({"query":"blue"})"));
        dispatch_once(epoll_fd.get(), core);
        CHECK(submitter.captured);
        auto built = RoutedCompletion::success(*submitter.captured, R"({"results":[]})");
        CHECK(std::holds_alternative<RoutedCompletion>(built));
        auto completion = std::get<RoutedCompletion>(std::move(built));

        core.close();
        CHECK(report.active == 0);

        int second_pair[2];
        make_pair(second_pair);
        UniqueFd second_peer{second_pair[0]};
        UniqueFd second_source{second_pair[1]};
        core.admit(second_source);
        CHECK(report.active == 1);

        core.complete(completion);
        CHECK(report.completion_received == 1);
        CHECK(report.completion_stale == 1);
        CHECK(report.completion_applied == 0);
        expect_no_data(second_peer.get());
        core.close();
    }

    // 6. 连接槽满：新源被拒绝并关闭
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};

        int first_pair[2];
        int second_pair[2];
        make_pair(first_pair);
        make_pair(second_pair);
        UniqueFd first_peer{first_pair[0]};
        UniqueFd second_peer{second_pair[0]};
        ProtocolConnectionConfig config;
        config.max_connections = 1;
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd first_source{first_pair[1]};
        UniqueFd second_source{second_pair[1]};
        core.admit(first_source);
        core.admit(second_source);
        CHECK(!second_source);
        CHECK(report.admitted == 1);
        CHECK(report.rejected == 1);
        CHECK(report.active == 1);
        core.close();
    }

    // 7. 期限配置非法与 timerfd 非法在创建核心前拒绝
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};

        ProtocolConnectionConfig config;
        ReactorReport report;
        for (const auto value : {-1LL, 86400001LL}) {
            config.idle_timeout_ms = value;
            bool idle_rejected = false;
            try {
                ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);
            } catch (const std::invalid_argument &) {
                idle_rejected = true;
            }
            CHECK(idle_rejected);

            config.idle_timeout_ms = 0;
            config.request_timeout_ms = value;
            bool request_rejected = false;
            try {
                ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);
            } catch (const std::invalid_argument &) {
                request_rejected = true;
            }
            CHECK(request_rejected);
            config.request_timeout_ms = 0;
        }

        bool timer_rejected = false;
        try {
            ProtocolConnectionCore core(epoll_fd.get(), -1, config, report, drain_requested);
        } catch (const std::invalid_argument &) {
            timer_rejected = true;
        }
        CHECK(timer_rejected);
    }

    // 8. idle 到期：真实 timerfd 唤醒后关闭连接并计入 idle_timeouts
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};
        CHECK(!finch::io::epoll_add(epoll_fd.get(), timer_fd.get(), EPOLLIN, 0));

        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        ProtocolConnectionConfig config;
        config.max_connections = 1;
        config.idle_timeout_ms = 20;
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd source{pair[1]};
        core.admit(source);
        core.check_deadlines();

        epoll_event event{};
        CHECK(::epoll_wait(epoll_fd.get(), &event, 1, 1000) == 1);
        CHECK(event.data.u64 == 0);
        core.check_deadlines();
        CHECK(report.idle_timeouts == 1);
        CHECK(report.request_timeouts == 0);
        CHECK(report.active == 0);
        CHECK(report.dropped == 1);
        CHECK(report.first_connection_error.value() == ETIMEDOUT);

        char byte = 0;
        CHECK(::recv(peer.get(), &byte, 1, 0) == 0);
        core.close();
    }

    // 9. request 到期：关闭 pending 连接，迟到 Completion 不再应用
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};
        CHECK(!finch::io::epoll_add(epoll_fd.get(), timer_fd.get(), EPOLLIN, 0));

        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        FakeSubmitter submitter;
        ProtocolConnectionConfig config;
        config.max_connections = 1;
        config.request_timeout_ms = 20;
        config.request_submitter = &submitter;
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd source{pair[1]};
        core.admit(source);
        send_all(peer.get(), wire(3, 0, 11, R"({"query":"blue"})"));
        dispatch_once(epoll_fd.get(), core);
        CHECK(submitter.captured);

        core.check_deadlines();
        epoll_event event{};
        CHECK(::epoll_wait(epoll_fd.get(), &event, 1, 1000) == 1);
        CHECK(event.data.u64 == 0);
        core.check_deadlines();
        CHECK(report.request_timeouts == 1);
        CHECK(report.idle_timeouts == 0);
        CHECK(report.active == 0);
        CHECK(report.requests == 1 && report.responses == 0);

        auto built = RoutedCompletion::success(*submitter.captured, R"({"results":[]})");
        CHECK(std::holds_alternative<RoutedCompletion>(built));
        auto completion = std::get<RoutedCompletion>(std::move(built));
        core.complete(completion);
        CHECK(report.completion_received == 1);
        CHECK(report.completion_stale == 1);
        CHECK(report.completion_applied == 0);
        CHECK(report.completion_rejected == 0);
        core.close();
    }

    // 10. pending 期间暂停 idle，响应排空后重新启动 idle
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};
        CHECK(!finch::io::epoll_add(epoll_fd.get(), timer_fd.get(), EPOLLIN, 0));

        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        FakeSubmitter submitter;
        ProtocolConnectionConfig config;
        config.max_connections = 1;
        config.idle_timeout_ms = 40;
        config.request_timeout_ms = 300;
        config.request_submitter = &submitter;
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd source{pair[1]};
        core.admit(source);
        core.check_deadlines();
        send_all(peer.get(), wire(3, 0, 12, R"({"query":"blue"})"));
        dispatch_once(epoll_fd.get(), core);
        CHECK(submitter.captured);
        core.check_deadlines();

        epoll_event event{};
        CHECK(::epoll_wait(epoll_fd.get(), &event, 1, 80) == 0);
        core.check_deadlines();
        CHECK(report.active == 1);
        CHECK(report.idle_timeouts == 0);
        CHECK(report.request_timeouts == 0);

        auto built = RoutedCompletion::success(*submitter.captured, R"({"results":[]})");
        CHECK(std::holds_alternative<RoutedCompletion>(built));
        auto completion = std::get<RoutedCompletion>(std::move(built));
        core.complete(completion);
        const auto response = receive_one(peer.get());
        CHECK(get_be(response, 6, 2) == 0x8003);
        CHECK(report.responses == 1);
        core.check_deadlines();

        CHECK(::epoll_wait(epoll_fd.get(), &event, 1, 1000) == 1);
        CHECK(event.data.u64 == 0);
        core.check_deadlines();
        CHECK(report.idle_timeouts == 1);
        CHECK(report.request_timeouts == 0);
        CHECK(report.active == 0);
        core.close();
    }

    // 11. 定时基础设施失败：设时异常必须向上传播，不伪装成普通连接超时
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};

        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        ProtocolConnectionConfig config;
        config.max_connections = 1;
        config.idle_timeout_ms = 20;
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), epoll_fd.get(), config, report, drain_requested);

        UniqueFd source{pair[1]};
        core.admit(source);
        bool failed = false;
        try {
            core.check_deadlines();
        } catch (const std::system_error &error) {
            failed = error.code().value() == EINVAL;
        }
        CHECK(failed);
        CHECK(report.idle_timeouts == 0);
        CHECK(report.active == 1);
        core.close();
    }

    // 12. 排空：关闭空闲/半包连接，保留 pending，响应排空后关闭且不处理缓存帧
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};

        int pending_pair[2];
        int idle_pair[2];
        int partial_pair[2];
        make_pair(pending_pair);
        make_pair(idle_pair);
        make_pair(partial_pair);
        UniqueFd pending_peer{pending_pair[0]};
        UniqueFd idle_peer{idle_pair[0]};
        UniqueFd partial_peer{partial_pair[0]};
        FakeSubmitter submitter;
        ProtocolConnectionConfig config;
        config.max_connections = 3;
        config.request_submitter = &submitter;
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd pending_source{pending_pair[1]};
        UniqueFd idle_source{idle_pair[1]};
        UniqueFd partial_source{partial_pair[1]};
        core.admit(pending_source);
        core.admit(idle_source);
        core.admit(partial_source);
        send_all(pending_peer.get(),
            wire(3, 0, 20, R"({"query":"blue"})") + wire(1, 0, 21, "{}"));
        send_all(partial_peer.get(), wire(1, 0, 22, "{}").substr(0, 10));
        dispatch_once(epoll_fd.get(), core);
        dispatch_once(epoll_fd.get(), core);
        CHECK(submitter.captured);
        CHECK(report.active == 3 && report.requests == 1 && report.responses == 0);

        drain_requested.store(finch::io::monotonic_now() + 5000000000LL);
        CHECK(!core.drained());
        CHECK(report.drain_started && report.state == ReactorState::draining);
        CHECK(report.active == 1 && report.drain_timeouts == 0);
        expect_closed(idle_peer.get());
        expect_closed(partial_peer.get());

        auto built = RoutedCompletion::success(*submitter.captured, R"({"results":[]})");
        CHECK(std::holds_alternative<RoutedCompletion>(built));
        auto completion = std::get<RoutedCompletion>(std::move(built));
        core.complete(completion);
        const auto response = receive_one(pending_peer.get());
        CHECK(get_be(response, 6, 2) == 0x8003);
        CHECK(get_be(response, 16, 8) == 20);
        CHECK(response.substr(24) == R"({"results":[]})");
        CHECK(report.requests == 1 && report.responses == 1);
        CHECK(report.drain_responses == 1 && report.drain_timeouts == 0);
        CHECK(report.active == 0);
        CHECK(core.drained());
        expect_closed(pending_peer.get()); // 缓存 PING 不再处理
        drain_requested.store(0);
    }

    // 13. 排空截止：真实 timerfd 关闭仍 pending 的连接，迟到 Completion 陈旧
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};
        CHECK(!finch::io::epoll_add(epoll_fd.get(), timer_fd.get(), EPOLLIN, 0));

        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        FakeSubmitter submitter;
        ProtocolConnectionConfig config;
        config.max_connections = 1;
        config.request_submitter = &submitter;
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd source{pair[1]};
        core.admit(source);
        send_all(peer.get(), wire(3, 0, 23, R"({"query":"blue"})"));
        dispatch_once(epoll_fd.get(), core);
        CHECK(submitter.captured);

        drain_requested.store(finch::io::monotonic_now() + 20000000LL);
        core.check_deadlines();
        CHECK(report.drain_started && report.active == 1);
        epoll_event event{};
        CHECK(::epoll_wait(epoll_fd.get(), &event, 1, 1000) == 1);
        CHECK(event.data.u64 == 0);
        core.check_deadlines();
        CHECK(report.drain_timeouts == 1 && report.request_timeouts == 0);
        CHECK(report.requests == 1 && report.responses == 0);
        CHECK(report.active == 0 && core.drained());
        expect_closed(peer.get());

        auto built = RoutedCompletion::success(*submitter.captured, R"({"results":[]})");
        CHECK(std::holds_alternative<RoutedCompletion>(built));
        auto completion = std::get<RoutedCompletion>(std::move(built));
        core.complete(completion);
        CHECK(report.completion_received == 1 && report.completion_stale == 1);
        CHECK(report.completion_applied == 0 && report.drain_timeouts == 1);
        drain_requested.store(0);
    }

    // 14. 原请求期限早于排空截止时，计 request_timeouts 而非 drain_timeouts
    {
        auto epoll_result = finch::io::create_epoll();
        CHECK(std::holds_alternative<UniqueFd>(epoll_result));
        UniqueFd epoll_fd{std::move(std::get<UniqueFd>(epoll_result))};
        auto timer_result = finch::io::create_deadline_timer();
        CHECK(std::holds_alternative<UniqueFd>(timer_result));
        UniqueFd timer_fd{std::move(std::get<UniqueFd>(timer_result))};
        CHECK(!finch::io::epoll_add(epoll_fd.get(), timer_fd.get(), EPOLLIN, 0));

        int pair[2];
        make_pair(pair);
        UniqueFd peer{pair[0]};
        FakeSubmitter submitter;
        ProtocolConnectionConfig config;
        config.max_connections = 1;
        config.request_timeout_ms = 20;
        config.request_submitter = &submitter;
        ReactorReport report;
        ProtocolConnectionCore core(epoll_fd.get(), timer_fd.get(), config, report, drain_requested);

        UniqueFd source{pair[1]};
        core.admit(source);
        send_all(peer.get(), wire(3, 0, 24, R"({"query":"blue"})"));
        dispatch_once(epoll_fd.get(), core);
        CHECK(submitter.captured);

        drain_requested.store(finch::io::monotonic_now() + 5000000000LL);
        core.check_deadlines();
        epoll_event event{};
        CHECK(::epoll_wait(epoll_fd.get(), &event, 1, 1000) == 1);
        CHECK(event.data.u64 == 0);
        core.check_deadlines();
        CHECK(report.request_timeouts == 1 && report.drain_timeouts == 0);
        CHECK(report.requests == 1 && report.responses == 0);
        CHECK(report.active == 0 && core.drained());
        drain_requested.store(0);
    }

    std::cout << "ok\n";
    return 0;
}
