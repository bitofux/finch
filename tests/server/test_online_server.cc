/*
 * PROJECT : FINCH
 * FILE    : test_online_server.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : OnlineServer 控制循环测试
 */

#include "../support/check.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <netinet/in.h>
#include <pthread.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

#include <finch/base/document_id.hpp>
#include <finch/base/snapshot_version.hpp>
#include <finch/document/document.hpp>
#include <finch/index/inverted_index.hpp>
#include <finch/index/lexicon.hpp>
#include <finch/index/weighted_index.hpp>
#include <finch/io/signalfd_source.hpp>
#include <finch/io/unique_fd.hpp>
#include <finch/server/online_server.hpp>
#include <finch/snapshot/manifest.hpp>
#include <finch/snapshot/writer.hpp>
#include <finch/text/term_frequency.hpp>

using namespace finch::protocol;
using namespace finch::server;
using finch::base::DocumentId;
using finch::base::SnapshotVersion;
using finch::document::Document;
using finch::index::IndexDocument;
using finch::index::InvertedIndex;
using finch::index::RecommendationDictionary;
using finch::index::WeightedIndex;
using finch::io::UniqueFd;
using finch::service::SearchService;
using finch::service::SearchServiceConfig;
using finch::snapshot::sha256_bytes;
using finch::snapshot::SnapshotLoadCompletion;
using finch::snapshot::SnapshotLoadSubmit;
using finch::snapshot::SnapshotMetadata;
using finch::snapshot::SnapshotWriteLimits;
using finch::snapshot::write_snapshot;

namespace {
namespace fs = std::filesystem;

const SnapshotWriteLimits write_limits{
    {{10000, 100000}, 100, 1000000, 100000}, {10000, 1000000, 10000000}};

struct Fixture {
    std::vector<Document> records;
    WeightedIndex search;
    RecommendationDictionary recommendation;
};

Fixture make_fixture() {
    std::vector<Document> records{
        {DocumentId{0}, "a.txt", "甲", "blue red", std::string{"http://h/docs/a.txt"}}};
    const std::vector<IndexDocument> input{
        {DocumentId{0}, {{{"blue", 1}, {"red", 1}}, 2}}};
    auto raw = InvertedIndex::build(
        input, {{1000, 10000, 1000, 1000, 10000}, 100, 10000, 100000, 100});
    CHECK(raw);
    auto weighted = WeightedIndex::build(std::move(raw).value(), {100, 1000, 10000});
    CHECK(weighted);
    const finch::text::RecommendationFrequencies frequencies{
        {{"blue", 2}, {"red", 8}}, 10, 5};
    auto rec = RecommendationDictionary::build(
        frequencies, {{1000, 10000, 1000, 1000, 10000}, 100, 100000, 1000, 10000});
    CHECK(rec);
    return {std::move(records), std::move(weighted).value(), std::move(rec).value()};
}

SnapshotMetadata metadata(std::uint64_t version,
    const std::string &build_version = "test-build-1",
    const std::string &search_config = "search-config") {
    return {SnapshotVersion{version},
        build_version,
        {sha256_bytes("search-input").value(), sha256_bytes(search_config).value()},
        {sha256_bytes("recommendation-input").value(),
            sha256_bytes("recommendation-config").value()}};
}

struct TempParent {
    fs::path root;

    TempParent() {
        root = fs::temp_directory_path()
               / ("finch-online-test-"
                   + sha256_bytes(std::to_string(reinterpret_cast<std::uintptr_t>(this)))
                         .value()
                         .substr(0, 12));
        fs::create_directories(root);
    }

    ~TempParent() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

bool publish(TempParent &parent,
    std::uint64_t version = 42,
    const std::string &build_version = "test-build-1",
    const std::string &search_config = "search-config") {
    auto fixture = make_fixture();
    return static_cast<bool>(write_snapshot(parent.root.string(),
        fixture.records,
        fixture.search,
        fixture.recommendation,
        metadata(version, build_version, search_config),
        write_limits));
}

SnapshotLoadCompletion wait_completion(OnlineServer &server) {
    for (int i = 0; i < 5000; ++i) {
        if (auto result = server.take_loaded_snapshot()) {
            return std::move(*result);
        }
        const auto ignored = server.run_once(0);
        (void)ignored;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(false);
    return {};
}

std::unique_ptr<SearchService> make_service(const TempParent &parent) {
    SearchServiceConfig config;
    config.parent = parent.root.string();
    config.version = 42;
    auto created = SearchService::create(config);
    CHECK(created);
    return std::move(created).value();
}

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

void send_all(int fd, const std::string &bytes) {
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto sent = ::send(fd, bytes.data() + offset, bytes.size() - offset, 0);
        CHECK(sent > 0);
        offset += static_cast<std::size_t>(sent);
    }
}

UniqueFd connect_local(std::uint16_t port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    CHECK(fd >= 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    CHECK(::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr) == 1);
    CHECK(::connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0);
    return UniqueFd{fd};
}

std::string wait_response(OnlineServer &server, int fd) {
    for (int i = 0; i < 200; ++i) {
        CHECK(!server.run_once(5));
        char buffer[1024] = {};
        const auto received = ::recv(fd, buffer, sizeof buffer, MSG_DONTWAIT);
        if (received > 0) {
            return std::string{buffer, static_cast<std::size_t>(received)};
        }
        CHECK(received < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
    }
    CHECK(false);
    return {};
}

std::string receive_exact(int fd, std::size_t size) {
    std::string bytes(size, '\0');
    std::size_t offset = 0;
    while (offset < size) {
        const auto received = ::recv(fd, bytes.data() + offset, size - offset, 0);
        if (received < 0 && errno == EINTR) {
            continue;
        }
        CHECK(received > 0);
        offset += static_cast<std::size_t>(received);
    }
    return bytes;
}

std::string receive_frame(int fd) {
    const auto header = receive_exact(fd, 24);
    const auto body_size = static_cast<std::size_t>(get_be(header, 12, 4));
    return header + receive_exact(fd, body_size);
}

void expect_closed(int fd) {
    char byte = 0;
    ssize_t received = 0;
    do {
        received = ::recv(fd, &byte, 1, 0);
    } while (received < 0 && errno == EINTR);
    CHECK(received == 0 || (received < 0 && errno == ECONNRESET));
}

bool connect_refused(std::uint16_t port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    CHECK(fd >= 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    CHECK(::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr) == 1);
    const int result =
        ::connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address));
    const int error = errno;
    ::close(fd);
    return result == -1 && error == ECONNREFUSED;
}

} // namespace

int main() {
    TempParent parent;
    CHECK(publish(parent));

    // 1. 空 service 与非法配置在启动前拒绝
    {
        auto missing = OnlineServer::create(nullptr, {});
        CHECK(std::holds_alternative<std::error_code>(missing));
        CHECK(std::get<std::error_code>(missing).value() == EINVAL);

        auto service = make_service(parent);
        OnlineServerConfig config;
        config.workers = 0;
        auto invalid = OnlineServer::create(std::move(service), config);
        CHECK(std::holds_alternative<std::error_code>(invalid));
        CHECK(std::get<std::error_code>(invalid).value() == EINVAL);

        auto id_service = make_service(parent);
        OnlineServerConfig id_config;
        id_config.connection.idle_timeout_ms = -1;
        auto id_invalid = OnlineServer::create(std::move(id_service), id_config);
        CHECK(std::holds_alternative<std::error_code>(id_invalid));
        CHECK(std::get<std::error_code>(id_invalid).value() == EINVAL);

        auto info_service = make_service(parent);
        OnlineServerConfig info_config;
        info_config.connection.service_info = info_service.get();
        auto info_invalid = OnlineServer::create(std::move(info_service), info_config);
        CHECK(std::holds_alternative<std::error_code>(info_invalid));
        CHECK(std::get<std::error_code>(info_invalid).value() == EINVAL);

        auto request_service = make_service(parent);
        OnlineServerConfig request_config;
        request_config.connection.request_timeout_ms = 86400001;
        auto request_invalid =
            OnlineServer::create(std::move(request_service), request_config);
        CHECK(std::holds_alternative<std::error_code>(request_invalid));
        CHECK(std::get<std::error_code>(request_invalid).value() == EINVAL);

        sigset_t original;
        CHECK(::pthread_sigmask(SIG_BLOCK, nullptr, &original) == 0);
        sigset_t unblocked = original;
        CHECK(::sigdelset(&unblocked, SIGINT) == 0);
        CHECK(::sigdelset(&unblocked, SIGTERM) == 0);
        CHECK(::pthread_sigmask(SIG_SETMASK, &unblocked, nullptr) == 0);
        auto signal_service = make_service(parent);
        OnlineServerConfig signal_config;
        signal_config.reactor.termination_signals = true;
        auto signal_invalid =
            OnlineServer::create(std::move(signal_service), signal_config);
        CHECK(std::holds_alternative<std::error_code>(signal_invalid));
        CHECK(std::get<std::error_code>(signal_invalid).value() == EINVAL);
        CHECK(::pthread_sigmask(SIG_SETMASK, &original, nullptr) == 0);
    }

    // 2. PING、SERVER_INFO、SEARCH 与停止报告
    {
        auto service = make_service(parent);
        OnlineServerConfig config;
        config.workers = 1;
        config.task_capacity = 4;
        config.completion_capacity = 4;
        config.completion_budget = 4;
        config.connection.max_connections = 4;
        auto created = OnlineServer::create(std::move(service), config);
        CHECK(std::holds_alternative<std::unique_ptr<OnlineServer>>(created));
        auto server =
            std::move(std::get<std::unique_ptr<OnlineServer>>(created));
        CHECK(server->port() != 0);

        UniqueFd client = connect_local(server->port());

        send_all(client.get(), wire(1, 0, 1, "{}"));
        const auto pong = wait_response(*server, client.get());
        CHECK(get_be(pong, 6, 2) == 0x8001);
        CHECK(get_be(pong, 10, 2) == 0);
        CHECK(get_be(pong, 16, 8) == 1);
        CHECK(pong.substr(24) == "{}");

        send_all(client.get(), wire(2, 0, 2, "{}"));
        const auto info = wait_response(*server, client.get());
        CHECK(get_be(info, 6, 2) == 0x8002);
        CHECK(get_be(info, 16, 8) == 2);
        CHECK(info.find("\"schema_version\":1") != std::string::npos);
        CHECK(info.find("\"command\":\"SERVER_INFO\"") != std::string::npos);
        CHECK(info.find("\"snapshot_version\":\"42\"") != std::string::npos);
        CHECK(info.find("\"build_version\":\"test-build-1\"") != std::string::npos);

        send_all(client.get(), wire(3, 0, 3, R"({"query":"blue"})"));
        const auto search = wait_response(*server, client.get());
        CHECK(get_be(search, 6, 2) == 0x8003);
        CHECK(get_be(search, 16, 8) == 3);
        CHECK(search.find("\"results\":[") != std::string::npos);

        const auto before = server->report();
        CHECK(!before.stopped);
        CHECK(before.reactor.state == ReactorState::running);
        CHECK(before.reactor.requests == 3);
        CHECK(before.reactor.responses == 3);
        CHECK(before.workers.succeeded >= 1);
        CHECK(!before.first_error);

        const auto metrics = server->metrics();
        CHECK(metrics.connections.accepted == 1);
        CHECK(metrics.connections.admitted == 1);
        CHECK(metrics.requests.by_type[0] == 1);
        CHECK(metrics.requests.by_type[1] == 1);
        CHECK(metrics.requests.by_type[2] == 1);
        CHECK(metrics.workers.count == 1);
        CHECK(metrics.workers.succeeded >= 1);
        CHECK(metrics.queries.search.count == 1);
        CHECK(metrics.index.version == 42);

        CHECK(!server->stop());
        const auto stopped = server->report();
        CHECK(stopped.stopped);
        CHECK(stopped.reactor.state == ReactorState::stopped);
        CHECK(stopped.reactor.active == 0);
        CHECK(!stopped.first_error);
        CHECK(!server->stop());
        CHECK(!server->run_once(0));
    }

    // 3. 真实 timerfd：空闲连接在期限后由 OnlineServer 关闭
    {
        auto service = make_service(parent);
        OnlineServerConfig config;
        config.workers = 1;
        config.connection.max_connections = 1;
        config.connection.idle_timeout_ms = 20;
        auto created = OnlineServer::create(std::move(service), config);
        CHECK(std::holds_alternative<std::unique_ptr<OnlineServer>>(created));
        auto server = std::move(std::get<std::unique_ptr<OnlineServer>>(created));

        UniqueFd client = connect_local(server->port());
        OnlineServerReport current;
        for (int i = 0; i < 200; ++i) {
            CHECK(!server->run_once(5));
            current = server->report();
            if (current.reactor.admitted == 1 && current.reactor.idle_timeouts == 1) {
                break;
            }
        }
        CHECK(current.reactor.admitted == 1);
        CHECK(current.reactor.idle_timeouts == 1);
        CHECK(current.reactor.active == 0);
        CHECK(current.reactor.first_connection_error.value() == ETIMEDOUT);
        CHECK(!current.first_error);
        CHECK(!server->stop());
    }

    // 4. 终止信号：观察首个值，信号后不再接入新连接
    {
        sigset_t original;
        CHECK(::pthread_sigmask(SIG_BLOCK, nullptr, &original) == 0);
        CHECK(!finch::io::block_termination_signals());

        auto service = make_service(parent);
        OnlineServerConfig config;
        config.workers = 1;
        config.connection.max_connections = 2;
        config.reactor.termination_signals = true;
        auto created = OnlineServer::create(std::move(service), config);
        CHECK(std::holds_alternative<std::unique_ptr<OnlineServer>>(created));
        auto server = std::move(std::get<std::unique_ptr<OnlineServer>>(created));
        CHECK(server->shutdown_signal() == 0);

        UniqueFd client = connect_local(server->port());
        for (int i = 0; i < 200 && server->report().reactor.admitted == 0; ++i) {
            CHECK(!server->run_once(5));
        }
        CHECK(server->report().reactor.admitted == 1);

        CHECK(::kill(::getpid(), SIGTERM) == 0);
        for (int i = 0; i < 200 && server->shutdown_signal() == 0; ++i) {
            CHECK(!server->run_once(5));
        }
        CHECK(server->shutdown_signal() == SIGTERM);
        CHECK(::kill(::getpid(), SIGINT) == 0);
        CHECK(!server->run_once(0));
        CHECK(server->shutdown_signal() == SIGTERM);

        UniqueFd late = connect_local(server->port());
        for (int i = 0; i < 5; ++i) {
            CHECK(!server->run_once(0));
        }
        CHECK(server->report().accepted == 1);
        CHECK(server->shutdown_signal() == SIGTERM);
        CHECK(!server->stop());
        CHECK(::pthread_sigmask(SIG_SETMASK, &original, nullptr) == 0);
    }

    // 5. 优雅关闭：排空在途响应，空闲/半包直接关闭，缓存后续帧不续读
    {
        auto service = make_service(parent);
        OnlineServerConfig config;
        config.workers = 1;
        config.task_capacity = 4;
        config.completion_capacity = 4;
        config.completion_budget = 4;
        config.connection.max_connections = 4;
        auto created = OnlineServer::create(std::move(service), config);
        CHECK(std::holds_alternative<std::unique_ptr<OnlineServer>>(created));
        auto server = std::move(std::get<std::unique_ptr<OnlineServer>>(created));

        UniqueFd pending = connect_local(server->port());
        UniqueFd idle = connect_local(server->port());
        UniqueFd partial = connect_local(server->port());
        for (int i = 0; i < 200 && server->report().reactor.admitted < 3; ++i) {
            CHECK(!server->run_once(5));
        }
        CHECK(server->report().reactor.admitted == 3);

        send_all(pending.get(),
            wire(3, 0, 30, R"({"query":"blue"})") + wire(1, 0, 31, "{}"));
        send_all(partial.get(), wire(1, 0, 32, "{}").substr(0, 10));
        for (int i = 0; i < 200 && server->report().reactor.requests < 1; ++i) {
            CHECK(!server->run_once(0));
        }
        CHECK(server->report().reactor.requests == 1);
        CHECK(server->report().reactor.responses == 0);

        const auto listener_port = server->port();
        CHECK(!server->shutdown(5000));
        const auto report = server->report();
        CHECK(report.stopped && !report.first_error);
        CHECK(report.reactor.state == ReactorState::stopped);
        CHECK(report.reactor.active == 0 && report.reactor.drain_started);
        CHECK(report.reactor.requests == 1 && report.reactor.responses == 1);
        CHECK(report.reactor.drain_responses == 1 && report.reactor.drain_timeouts == 0);
        CHECK(report.workers.succeeded >= 1);
        CHECK(server->port() == 0);
        CHECK(connect_refused(listener_port));

        const auto response = receive_frame(pending.get());
        CHECK(get_be(response, 6, 2) == 0x8003);
        CHECK(get_be(response, 16, 8) == 30);
        CHECK(response.substr(24).find("\"results\":[") != std::string::npos);
        expect_closed(pending.get());
        expect_closed(idle.get());
        expect_closed(partial.get());

        const auto metrics = server->metrics();
        CHECK(metrics.shutdown.started && metrics.shutdown.finished);
        CHECK(metrics.shutdown.drain_responses == 1);
        CHECK(metrics.shutdown.drain_timeouts == 0);
        CHECK(!server->shutdown(-1));
        CHECK(!server->stop());
    }

    // 6. shutdown 期限：0 立即截止 pending；非法时长保持运行态
    {
        auto service = make_service(parent);
        OnlineServerConfig config;
        config.workers = 1;
        config.task_capacity = 4;
        config.completion_capacity = 4;
        config.completion_budget = 4;
        config.connection.max_connections = 2;
        auto created = OnlineServer::create(std::move(service), config);
        CHECK(std::holds_alternative<std::unique_ptr<OnlineServer>>(created));
        auto server = std::move(std::get<std::unique_ptr<OnlineServer>>(created));

        const auto port = server->port();
        CHECK(server->shutdown(-1).value() == EINVAL);
        CHECK(server->shutdown(86400001).value() == EINVAL);
        CHECK(server->port() == port && !server->report().stopped);
        CHECK(!server->metrics().shutdown.started);

        UniqueFd client = connect_local(port);
        for (int i = 0; i < 200 && server->report().reactor.admitted < 1; ++i) {
            CHECK(!server->run_once(5));
        }
        CHECK(server->report().reactor.admitted == 1);
        send_all(client.get(), wire(3, 0, 40, R"({"query":"blue"})"));
        for (int i = 0; i < 200 && server->report().reactor.requests < 1; ++i) {
            CHECK(!server->run_once(0));
        }
        CHECK(server->report().reactor.requests == 1);
        CHECK(server->report().reactor.responses == 0);

        CHECK(!server->shutdown(0));
        const auto report = server->report();
        CHECK(report.stopped && !report.first_error);
        CHECK(report.reactor.drain_started);
        CHECK(report.reactor.state == ReactorState::stopped);
        CHECK(report.reactor.active == 0 && report.reactor.drain_timeouts == 1);
        CHECK(report.reactor.drain_responses == 0);
        CHECK(report.reactor.requests == 1 && report.reactor.responses == 0);
        CHECK(report.workers.succeeded >= 1);
        expect_closed(client.get());
        const auto metrics = server->metrics();
        CHECK(metrics.shutdown.started && metrics.shutdown.finished);
        CHECK(metrics.shutdown.drain_timeouts == 1);
        CHECK(!server->shutdown(-1));
        CHECK(!server->stop());
    }

    // 7. G5 快照控制：提交/忙/取完成/相容检查/显式发布/停止后拒绝
    {
        TempParent versions;
        CHECK(publish(versions, 42));
        CHECK(publish(versions, 43, "test-build-2"));
        CHECK(publish(versions, 44, "test-build-3", "different-search-config"));

        auto config = [&versions] {
            auto service_config = SearchServiceConfig{};
            service_config.parent = versions.root.string();
            service_config.version = 42;
            return service_config;
        };
        auto created_service = SearchService::create(config());
        CHECK(created_service);
        OnlineServerConfig server_config;
        server_config.workers = 1;
        server_config.connection.max_connections = 4;
        auto created =
            OnlineServer::create(std::move(created_service.value()), server_config);
        CHECK(std::holds_alternative<std::unique_ptr<OnlineServer>>(created));
        auto server = std::move(std::get<std::unique_ptr<OnlineServer>>(created));
        CHECK(server->current_snapshot()->manifest()->snapshot == SnapshotVersion{42});
        CHECK(!server->take_loaded_snapshot());
        CHECK(!server->snapshot_compatible(nullptr));

        UniqueFd client = connect_local(server->port());
        send_all(client.get(), wire(2, 0, 70, "{}"));
        const auto info42 = wait_response(*server, client.get());
        CHECK(info42.find("\"snapshot_version\":\"42\"") != std::string::npos);

        const auto request43 = server->snapshot_request(43);
        CHECK(request43);
        CHECK(request43.value().version == SnapshotVersion{43});
        CHECK(server->try_load_snapshot(request43.value()) == SnapshotLoadSubmit::accepted);
        CHECK(server->try_load_snapshot(request43.value()) == SnapshotLoadSubmit::busy);
        auto loaded43 = wait_completion(*server);
        CHECK(loaded43.requested_version == 43);
        CHECK(loaded43.report && !loaded43.exception && loaded43.report->outcome);
        const auto candidate43 = loaded43.report->outcome.value();
        CHECK(server->snapshot_compatible(candidate43));
        CHECK(server->current_snapshot()->manifest()->snapshot == SnapshotVersion{42});
        CHECK(server->publish_snapshot(candidate43)
              == finch::base::SysResult<finch::snapshot::SnapshotPublishResult>{
                  finch::snapshot::SnapshotPublishResult::published});
        CHECK(server->publish_snapshot(candidate43)
              == finch::base::SysResult<finch::snapshot::SnapshotPublishResult>{
                  finch::snapshot::SnapshotPublishResult::unchanged});
        CHECK(server->current_snapshot()->manifest()->snapshot == SnapshotVersion{43});
        CHECK(server->metrics().index.version == 43);
        send_all(client.get(), wire(2, 0, 71, "{}"));
        const auto info43 = wait_response(*server, client.get());
        CHECK(info43.find("\"snapshot_version\":\"43\"") != std::string::npos);
        CHECK(info43.find("\"build_version\":\"test-build-2\"") != std::string::npos);

        const auto request44 = server->snapshot_request(44);
        CHECK(request44);
        CHECK(server->publish_snapshot(nullptr)
              == finch::base::SysResult<finch::snapshot::SnapshotPublishResult>{
                  finch::snapshot::SnapshotPublishResult::invalid_candidate});
        CHECK(server->try_load_snapshot(request44.value()) == SnapshotLoadSubmit::accepted);
        CHECK(server->try_load_snapshot(request44.value()) == SnapshotLoadSubmit::busy);
        // 停止后仍可取已完成值，但新提交与发布均被拒绝
        CHECK(!server->stop());
        const auto loaded44 = server->take_loaded_snapshot();
        CHECK(loaded44 && loaded44->requested_version == 44);
        CHECK(loaded44 && loaded44->report && loaded44->report->outcome);
        CHECK(loaded44 && !server->snapshot_compatible(loaded44->report->outcome.value()));
        CHECK(server->try_load_snapshot(request44.value()) == SnapshotLoadSubmit::stopped);
        const auto publish_stopped = server->publish_snapshot(candidate43);
        CHECK(std::holds_alternative<std::error_code>(publish_stopped));
        CHECK(std::get<std::error_code>(publish_stopped).value() == ECANCELED);
        CHECK(server->current_snapshot()->manifest()->snapshot == SnapshotVersion{43});
    }

    // 8. G5 shutdown 后拒绝新加载与发布，完成值仍可取
    {
        auto service = make_service(parent);
        OnlineServerConfig config;
        config.workers = 1;
        auto created = OnlineServer::create(std::move(service), config);
        CHECK(std::holds_alternative<std::unique_ptr<OnlineServer>>(created));
        auto server = std::move(std::get<std::unique_ptr<OnlineServer>>(created));
        const auto request42 = server->snapshot_request(42);
        CHECK(request42);
        CHECK(server->try_load_snapshot(request42.value()) == SnapshotLoadSubmit::accepted);
        CHECK(!server->shutdown(0));
        CHECK(server->try_load_snapshot(request42.value()) == SnapshotLoadSubmit::stopped);
        CHECK(std::holds_alternative<std::error_code>(
            server->publish_snapshot(server->current_snapshot())));
        CHECK(std::get<std::error_code>(
                  server->publish_snapshot(server->current_snapshot()))
                  .value()
              == ECANCELED);
        const auto done = server->take_loaded_snapshot();
        CHECK(done && done->requested_version == 42);
    }

    // 9. G6.2 SIGUSR1 只累计重载通知，不改变停止信号
    {
        sigset_t original;
        CHECK(::pthread_sigmask(SIG_BLOCK, nullptr, &original) == 0);
        CHECK(!finch::io::block_termination_signals(true));

        auto service = make_service(parent);
        OnlineServerConfig config;
        config.workers = 1;
        config.reactor.termination_signals = true;
        config.reactor.reload_signal = true;
        auto created = OnlineServer::create(std::move(service), config);
        CHECK(std::holds_alternative<std::unique_ptr<OnlineServer>>(created));
        auto server = std::move(std::get<std::unique_ptr<OnlineServer>>(created));
        CHECK(server->take_reload_requests() == 0);

        CHECK(::kill(::getpid(), SIGUSR1) == 0);
        std::size_t received = 0;
        for (int i = 0; i < 200 && received == 0; ++i) {
            CHECK(!server->run_once(5));
            received += server->take_reload_requests();
        }
        CHECK(received == 1);
        CHECK(server->shutdown_signal() == 0);
        CHECK(server->take_reload_requests() == 0);
        CHECK(!server->stop());
        CHECK(::pthread_sigmask(SIG_SETMASK, &original, nullptr) == 0);

        // reload_signal 必须与 termination_signals 同时开启
        auto invalid_service = make_service(parent);
        OnlineServerConfig invalid_config;
        invalid_config.reactor.reload_signal = true;
        auto invalid = OnlineServer::create(std::move(invalid_service), invalid_config);
        CHECK(std::holds_alternative<std::error_code>(invalid));
        CHECK(std::get<std::error_code>(invalid).value() == EINVAL);
    }

    std::cout << "ok\n";
    return 0;
}
