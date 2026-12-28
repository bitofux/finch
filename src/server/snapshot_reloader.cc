/*
 * PROJECT : FINCH
 * FILE    : snapshot_reloader.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-28
 * BRIEF   : 重新加载通知到快照发布的控制流程实现
 */

#include <finch/server/snapshot_reloader.hpp>

#include <iostream>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>

#include <finch/base/decimal.hpp>
#include <finch/io/file_read.hpp>

namespace finch::server {

namespace {

using observability::Code;
using observability::Event;
using observability::Level;

constexpr std::uint64_t control_file_limit = 64; // 版本号最多 20 位数字加空白

// 去掉首尾空白（含换行，便于 echo 2 > file），其余必须是规范十进制
bool parse_version(std::string_view text, std::uint64_t &version) {
    constexpr std::string_view blanks = " \t\r\n";
    const auto first = text.find_first_not_of(blanks);
    if (first == std::string_view::npos) {
        return false;
    }
    const auto last = text.find_last_not_of(blanks);
    return base::parse_decimal(text.substr(first, last - first + 1), version);
}

} // namespace

SnapshotReloader::SnapshotReloader(
    OnlineServer &server, std::string control_file, observability::Logger *logger)
    : server_(server), control_file_(std::move(control_file)), logger_(logger) {}

void SnapshotReloader::report(Event event,
    Code code,
    Level level,
    std::optional<std::uint64_t> version,
    std::optional<std::uint64_t> elapsed,
    int native_error) const {
    if (logger_ != nullptr && logger_->enabled(level)) {
        observability::Record record;
        record.level = level;
        record.module = observability::Module::server;
        record.event = event;
        record.code = code;
        record.index_version = version;
        record.elapsed_us = elapsed;
        record.native_error = native_error;
        logger_->write(record);
    } else if (event == Event::reload_failed) {
        // 日志关闭或级别更高时失败仍须让运维看到
        std::cerr << "热加载失败，保留当前版本，code=" << static_cast<int>(code) << '\n';
    }
}

std::uint64_t SnapshotReloader::elapsed_us() const {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - started_)
                                          .count());
}

void SnapshotReloader::request() {
    auto bytes = io::read_file_limited(control_file_, control_file_limit);
    std::uint64_t version = 0;
    if (!bytes || !parse_version(bytes.value(), version)) {
        report(Event::reload_failed, Code::reload_file, Level::warn, std::nullopt);
        return;
    }
    if (loading_) {
        report(Event::reload_failed, Code::reload_busy, Level::warn, version);
        return;
    }
    const auto current = server_.current_snapshot();
    if (current && current->manifest() && current->manifest()->snapshot.value() == version) {
        report(Event::reload_unchanged, Code::ok, Level::info, version);
        return;
    }
    auto load = server_.snapshot_request(version);
    if (!load) {
        report(Event::reload_failed, Code::reload_load, Level::warn, version);
        return;
    }
    switch (server_.try_load_snapshot(std::move(load).value())) {
        case snapshot::SnapshotLoadSubmit::accepted:
            loading_ = true;
            requested_ = version;
            started_ = std::chrono::steady_clock::now();
            report(Event::reload_started, Code::ok, Level::info, version);
            return;
        case snapshot::SnapshotLoadSubmit::busy:
            report(Event::reload_failed, Code::reload_busy, Level::warn, version);
            return;
        case snapshot::SnapshotLoadSubmit::stopped:
            report(Event::reload_failed, Code::queue_closed, Level::warn, version);
            return;
    }
}

void SnapshotReloader::poll() {
    if (!loading_) {
        return;
    }
    auto done = server_.take_loaded_snapshot();
    if (!done) {
        return;
    }
    loading_ = false;
    const auto took = elapsed_us();
    const auto version = requested_;
    if (done->exception || !done->report || !done->report->outcome) {
        report(Event::reload_failed, Code::reload_load, Level::warn, version, took);
        return;
    }
    const snapshot::SnapshotHandle candidate = done->report->outcome.value();
    if (!server_.snapshot_compatible(candidate)) {
        report(Event::reload_failed, Code::reload_incompatible, Level::warn, version, took);
        return;
    }
    const auto published = server_.publish_snapshot(candidate);
    if (const auto *error = std::get_if<std::error_code>(&published)) {
        // 停止或排空期间拒绝发布（ECANCELED）：不是故障，但本次切换没有生效
        report(Event::reload_failed, Code::queue_closed, Level::warn, version, took, error->value());
        return;
    }
    switch (std::get<snapshot::SnapshotPublishResult>(published)) {
        case snapshot::SnapshotPublishResult::published:
            report(Event::reload_published, Code::ok, Level::info, version, took);
            return;
        case snapshot::SnapshotPublishResult::unchanged:
            report(Event::reload_unchanged, Code::ok, Level::info, version, took);
            return;
        case snapshot::SnapshotPublishResult::invalid_candidate:
            report(Event::reload_failed, Code::publication_failed, Level::warn, version, took);
            return;
    }
}

} // namespace finch::server
