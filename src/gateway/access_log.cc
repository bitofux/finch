/*
 * PROJECT : FINCH
 * FILE    : access_log.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-29
 * BRIEF   : 网关访问日志实现
 */

#include <finch/gateway/access_log.hpp>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <nlohmann/json.hpp>
#include <unistd.h>

namespace finch::gateway {

namespace {

const char *outcome_name(Outcome outcome) noexcept {
    switch (outcome) {
        case Outcome::ok: return "ok";
        case Outcome::rejected: return "rejected";
        case Outcome::backend_error: return "backend_error";
        case Outcome::read_timeout: return "read_timeout";
        case Outcome::client_closed: return "client_closed";
        case Outcome::write_failed: return "write_failed";
        case Outcome::overloaded: return "overloaded";
    }
    return "unknown";
}

// UTC，毫秒精度
std::string timestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto seconds = std::chrono::system_clock::to_time_t(now);
    const auto millis =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    std::tm parts{};
    ::gmtime_r(&seconds, &parts);
    char date[32];
    std::strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", &parts);
    char text[48];
    std::snprintf(text, sizeof text, "%s.%03dZ", date, static_cast<int>(millis));
    return text;
}

} // namespace

base::Result<std::unique_ptr<AccessLog>> AccessLog::create(const std::string &file) {
    io::UniqueFd fd(file.empty()
                        ? ::fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3)
                        : ::open(file.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0640));
    if (!fd) {
        return base::Result<std::unique_ptr<AccessLog>>::failure(
            base::Error{"无法打开访问日志", "gateway.log"});
    }
    return base::Result<std::unique_ptr<AccessLog>>::success(
        std::unique_ptr<AccessLog>(new AccessLog(std::move(fd))));
}

void AccessLog::write(const AccessRecord &record) noexcept {
    try {
        nlohmann::ordered_json json;
        json["ts"] = timestamp();
        json["request_id"] = record.request_id;
        json["frame_id"] = std::to_string(record.frame_id);
        json["path"] = record.path.substr(0, max_logged_path_bytes);
        json["status"] = record.status;
        json["outcome"] = outcome_name(record.outcome);
        json["query_bytes"] = record.query_bytes;
        json["backend_us"] = record.backend_us;
        json["total_us"] = record.total_us;
        // path 来自客户端：非法 UTF-8 用替换字符，不抛异常
        auto line = json.dump(-1, ' ', false, nlohmann::ordered_json::error_handler_t::replace);
        line += '\n';
        const std::lock_guard<std::mutex> lock(mutex_);
        std::size_t offset = 0;
        while (offset < line.size()) {
            const auto written = ::write(fd_.get(), line.data() + offset, line.size() - offset);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) return;
            offset += static_cast<std::size_t>(written);
        }
    } catch (...) {
        // 日志失败只丢本行
    }
}

} // namespace finch::gateway
