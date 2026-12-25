/*
 * PROJECT : FINCH
 * FILE    : logger.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-25
 * BRIEF   : 结构化日志实现 
 */

#include <finch/observability/logger.hpp>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <mutex>
#include <pthread.h>
#include <signal.h>
#include <stdexcept>
#include <string>
#include <system_error>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

#include <finch/io/path_open.hpp>
#include <finch/io/unique_fd.hpp>

#include <nlohmann/json.hpp>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/sink.h>

namespace finch::observability {

namespace {

using Json = nlohmann::json;
constexpr std::size_t line_limit = 2048;

// 复制 stderr 作为独立 fd，避免后续进程重定向影响
io::UniqueFd stderr_target() {
    const int fd = ::fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 0);
    if (fd < 0) {
        throw std::system_error(errno, std::generic_category());
    }
    return io::UniqueFd(fd);
}

::spdlog::level::level_enum spd_level(Level level) {
    switch (level) {
        case Level::debug:
            return ::spdlog::level::debug;
        case Level::info:
            return ::spdlog::level::info;
        case Level::warn:
            return ::spdlog::level::warn;
        case Level::error:
            return ::spdlog::level::err;
        case Level::off:
            return ::spdlog::level::off;
    }
    throw std::invalid_argument("invalid log level");
}

const char *level_name(Level level) {
    switch (level) {
        case Level::debug:
            return "debug";
        case Level::info:
            return "info";
        case Level::warn:
            return "warn";
        case Level::error:
            return "error";
        case Level::off:
            return "off";
    }
    throw std::invalid_argument("invalid log level");
}

const char *module_name(Module module) {
    switch (module) {
        case Module::server:
            return "server";
        case Module::reactor:
            return "reactor";
        case Module::worker:
            return "worker";
        case Module::cache:
            return "cache";
    }
    throw std::invalid_argument("invalid log module");
}

const char *event_name(Event event) {
    switch (event) {
#define FINCH_LOG_EVENT(name)                                                                      \
    case Event::name:                                                                              \
        return #name
        FINCH_LOG_EVENT(server_starting);
        FINCH_LOG_EVENT(server_started);
        FINCH_LOG_EVENT(server_stopped);
        FINCH_LOG_EVENT(server_failed);
        FINCH_LOG_EVENT(connection_opened);
        FINCH_LOG_EVENT(connection_closed);
        FINCH_LOG_EVENT(request_received);
        FINCH_LOG_EVENT(task_submitted);
        FINCH_LOG_EVENT(task_rejected);
        FINCH_LOG_EVENT(cache_lookup);
        FINCH_LOG_EVENT(query_finished);
        FINCH_LOG_EVENT(completion_published);
        FINCH_LOG_EVENT(completion_rejected);
        FINCH_LOG_EVENT(completion_applied);
        FINCH_LOG_EVENT(completion_stale);
        FINCH_LOG_EVENT(output_limited);
        FINCH_LOG_EVENT(idle_expired);
        FINCH_LOG_EVENT(request_expired);
        FINCH_LOG_EVENT(reload_started);
        FINCH_LOG_EVENT(reload_published);
        FINCH_LOG_EVENT(reload_unchanged);
        FINCH_LOG_EVENT(reload_failed);
#undef FINCH_LOG_EVENT
    }
    throw std::invalid_argument("invalid log event");
}

const char *code_name(Code code) {
    switch (code) {
#define FINCH_LOG_CODE(name)                                                                       \
    case Code::name:                                                                               \
        return #name
        FINCH_LOG_CODE(ok);
        FINCH_LOG_CODE(service_load);
        FINCH_LOG_CODE(server_io);
        FINCH_LOG_CODE(local_exception);
        FINCH_LOG_CODE(io_error);
        FINCH_LOG_CODE(timeout);
        FINCH_LOG_CODE(queue_full);
        FINCH_LOG_CODE(queue_closed);
        FINCH_LOG_CODE(invalid_task);
        FINCH_LOG_CODE(business_error);
        FINCH_LOG_CODE(stale_identity);
        FINCH_LOG_CODE(output_limit);
        FINCH_LOG_CODE(publication_failed);
        FINCH_LOG_CODE(protocol_error);
        FINCH_LOG_CODE(reload_file);
        FINCH_LOG_CODE(reload_busy);
        FINCH_LOG_CODE(reload_load);
        FINCH_LOG_CODE(reload_incompatible);
#undef FINCH_LOG_CODE
    }
    throw std::invalid_argument("invalid log code");
}

Json number_or_null(const std::optional<std::uint64_t> &value) {
    return value ? Json(*value) : Json(nullptr);
}

Json decimal_or_null(const std::optional<std::uint64_t> &value) {
    return value ? Json(std::to_string(*value)) : Json(nullptr);
}

Json cache_name(CacheState value) {
    switch (value) {
        case CacheState::not_checked:
            return nullptr;
        case CacheState::disabled:
            return "disabled";
        case CacheState::miss:
            return "miss";
        case CacheState::hit:
            return "hit";
        case CacheState::unavailable:
            return "unavailable";
    }
    throw std::invalid_argument("invalid log cache state");
}

// 生成固定 17 键的日志信封
Json envelope(const Record &record) {
    const auto time = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch())
                          .count();
    return Json{{"schema_version", 1},
        {"time_unix_us", std::to_string(time)},
        {"level", level_name(record.level)},
        {"module", module_name(record.module)},
        {"event", event_name(record.event)},
        {"code", code_name(record.code)},
        {"thread_id", std::to_string(::syscall(SYS_gettid))},
        {"reactor_id", number_or_null(record.reactor_id)},
        {"connection_id", number_or_null(record.connection_id)},
        {"generation", decimal_or_null(record.generation)},
        {"request_id", decimal_or_null(record.request_id)},
        {"index_version", decimal_or_null(record.index_version)},
        {"elapsed_us", number_or_null(record.elapsed_us)},
        {"result_count", number_or_null(record.result_count)},
        {"cache_state", cache_name(record.cache_state)},
        {"native_error", record.native_error}};
}

// 写管道时只屏蔽当前线程 SIGPIPE，并消费本次 write 产生的新信号
class PipeGuard final {
public:
    PipeGuard() {
        ::sigemptyset(&one_);
        ::sigaddset(&one_, SIGPIPE);
        const int error = ::pthread_sigmask(SIG_BLOCK, &one_, &old_);
        if (error != 0) {
            throw std::system_error(error, std::generic_category());
        }
        sigset_t pending{};
        if (::sigpending(&pending) < 0) {
            const auto saved = errno;
            (void)::pthread_sigmask(SIG_SETMASK, &old_, nullptr);
            throw std::system_error(saved, std::generic_category());
        }
        pending_ = ::sigismember(&pending, SIGPIPE) == 1;
    }

    void broken() noexcept {
        if (!pending_) {
            const timespec zero{};
            (void)::sigtimedwait(&one_, nullptr, &zero);
        }
    }

    ~PipeGuard() {
        (void)::pthread_sigmask(SIG_SETMASK, &old_, nullptr);
    }

private:
    sigset_t one_{};
    sigset_t old_{};
    bool pending_ = false; // 调用前已有 pending SIGPIPE 时不消费
};

// 同步 fd sink：负责完整写入、行上限和粘滞失败
class FdSink final : public ::spdlog::sinks::base_sink<std::mutex> {
public:
    FdSink(io::UniqueFd fd, std::atomic<bool> &failed) noexcept
        : fd_(std::move(fd)), failed_(failed) {}

private:
    io::UniqueFd fd_;           // 输出目标
    std::atomic<bool> &failed_; // 由 Logger::Impl 持有

    void sink_it_(const ::spdlog::details::log_msg &message) override {
        if (failed_.load(std::memory_order_relaxed)) {
            return;
        }
        try {
            PipeGuard signals;
            ::spdlog::memory_buf_t bytes;
            formatter_->format(message, bytes);
            if (bytes.size() > line_limit) {
                throw ::spdlog::spdlog_ex("bounded log record");
            }
            std::size_t done = 0;
            unsigned interruptions = 0;
            // 2. 循环写完整个缓冲区
            while (done < bytes.size()) {
                const auto n = ::write(fd_.get(), bytes.data() + done, bytes.size() - done);
                if (n < 0 && errno == EINTR && ++interruptions <= 128) {
                    continue;
                }
                if (n <= 0) {
                    if (n < 0 && errno == EPIPE) {
                        signals.broken();
                    }
                    throw ::spdlog::spdlog_ex("log write failed");
                }
                done += static_cast<std::size_t>(n);
            }
        } catch (...) {
            // 在 sink 锁内发布失败，防止排队调用继续写部分行
            failed_.store(true, std::memory_order_relaxed);
            throw;
        }
    }

    void flush_() override {}
};

[[noreturn]] void file_error(int error = errno) {
    throw std::system_error(error, std::generic_category());
}

/**
 * 固定日志父目录 fd，并按文件族规则预留全新 0600 文件；
 * 轮转和归档命名交给 spdlog 原生 sink。
 */
class FileTarget final {
public:
    FileTarget(std::string_view input, std::size_t archives) {
        // 1. 逐段打开父目录，拒绝符号链接与 ..
        auto opened = io::open_parent_nofollow(input);
        if (const auto *error = std::get_if<std::error_code>(&opened)) {
            file_error(error->value());
        }
        auto &parent = std::get<io::ParentAndName>(opened);
        directory_ = std::move(parent.directory);
        name_ = std::move(parent.name);

        // 2. 父目录必须属于当前有效用户且不允许组/其他用户写入
        struct stat metadata{};
        if (::fstat(directory_.get(), &metadata) < 0) {
            file_error();
        }
        if (metadata.st_uid != ::geteuid() || (metadata.st_mode & 0022) != 0) {
            file_error(EACCES);
        }

        // 3. 拒绝已有当前文件或配置范围内的归档文件族
        for (std::size_t i = 0; i <= archives; ++i) {
            const auto name = ::spdlog::sinks::rotating_file_sink_st::calc_filename(name_, i);
            if (::fstatat(directory_.get(), name.c_str(), &metadata, AT_SYMLINK_NOFOLLOW) == 0) {
                file_error(EEXIST);
            }
            if (errno != ENOENT) {
                file_error();
            }
        }
    }

    // spdlog 通过 /proc/self/fd 使用已固定的父目录 fd
    std::string filename() const {
        return "/proc/self/fd/" + std::to_string(directory_.get()) + "/" + name_;
    }

    // 在 spdlog 打开前用 O_EXCL 预留当前文件，阻止回退时截断旧文件
    void prepare() {
        reserved_ = io::UniqueFd(::openat(directory_.get(),
            name_.c_str(),
            O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
            0600));
        if (!reserved_) {
            file_error();
        }
        if (::fchmod(reserved_.get(), 0600) < 0 || ::fstat(reserved_.get(), &expected_) < 0) {
            file_error();
        }
    }

    // 核对 spdlog 打开的是刚预留的同一文件，并关闭 stdio 缓冲
    void opened(std::FILE *file) {
        const int fd = ::fileno(file);
        struct stat metadata{};
        if (fd < 0 || ::fstat(fd, &metadata) < 0) {
            file_error();
        }
        if (!S_ISREG(metadata.st_mode) || metadata.st_dev != expected_.st_dev
            || metadata.st_ino != expected_.st_ino) {
            file_error(EINVAL);
        }
        const int flags = ::fcntl(fd, F_GETFD);
        if (flags < 0 || ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC) < 0) {
            file_error();
        }
        if (::setvbuf(file, nullptr, _IONBF, 0) != 0) {
            file_error(EIO);
        }
        reserved_ = io::UniqueFd{};
    }

private:
    io::UniqueFd directory_; // 固定的父目录 fd
    io::UniqueFd reserved_;  // prepare() 预留、opened() 校验后释放的 fd
    std::string name_;       // 当前日志文件名
    struct stat expected_{}; // 预留文件的设备号与 inode
};

// 把 FileTarget 接入 spdlog 文件打开生命周期
::spdlog::file_event_handlers file_handlers(const std::shared_ptr<FileTarget> &target) {
    ::spdlog::file_event_handlers handlers;
    handlers.before_open = [target](const ::spdlog::filename_t &) {
        target->prepare();
    };
    handlers.after_open = [target](const ::spdlog::filename_t &, std::FILE *file) {
        target->opened(file);
    };
    return handlers;
}

/**
 * 外层带互斥锁的轮转 sink：内部调用无锁 rotating_file_sink_st，
 * 并在写入失败时发布粘滞失败标志。
 */
class RotatingSink final : public ::spdlog::sinks::base_sink<std::mutex> {
public:
    RotatingSink(std::string_view file, Rotation rotation, std::atomic<bool> &failed)
        : target_(std::make_shared<FileTarget>(file, rotation.max_files)),
          output_(target_->filename(),
              rotation.max_bytes,
              rotation.max_files,
              false,
              file_handlers(target_)),
          failed_(failed) {}

private:
    std::shared_ptr<FileTarget> target_;            // 保持父目录 fd 覆盖 output_ 生命周期
    ::spdlog::sinks::rotating_file_sink_st output_; // 仅在外层 sink 锁内调用
    std::atomic<bool> &failed_;                     // 与 Logger::Impl 共享的失败标志

    void sink_it_(const ::spdlog::details::log_msg &message) override {
        if (failed_.load(std::memory_order_relaxed)) {
            return;
        }
        try {
            output_.log(message);
        } catch (...) {
            failed_.store(true, std::memory_order_relaxed);
            throw;
        }
    }

    void flush_() override {}

    void set_formatter_(std::unique_ptr<::spdlog::formatter> formatter) override {
        output_.set_formatter(std::move(formatter));
    }
};
} // namespace

struct Logger::Impl {
    Level minimum;
    std::atomic<bool> failed{false};
    std::unique_ptr<::spdlog::logger> output;

    explicit Impl(Level level) : minimum(level) {}
};

Logger::Logger(std::unique_ptr<Impl> state) noexcept : state_(std::move(state)) {}

Logger::~Logger() noexcept = default;

base::Result<std::unique_ptr<Logger>> Logger::create(
    Level level, std::string_view file, Rotation rotation) {
    using Output = base::Result<std::unique_ptr<Logger>>;
    // 1. 参数基础校验
    if (level < Level::debug || level > Level::off || rotation.max_bytes < line_limit
        || rotation.max_bytes > 1073741824 || rotation.max_files < 1 || rotation.max_files > 20) {
        return Output::failure({"日志级别或参数不相容", "log.argument"});
    }
    if (level == Level::off && !file.empty()) {
        return Output::failure({"关闭日志时不能指定日志文件", "log.argument"});
    }

    try {
        auto impl = std::make_unique<Impl>(level);
        if (level != Level::off) {
            // auto sink = std::make_shared<FdSink>(stderr_target(), impl->failed);
            // impl->output = std::make_unique<::spdlog::logger>("finch", std::move(sink));
            std::shared_ptr<::spdlog::sinks::sink> sink;
            if (file.empty()) {
                sink = std::make_shared<FdSink>(stderr_target(), impl->failed);
            } else {
                sink = std::make_shared<RotatingSink>(file, rotation, impl->failed);
            }
            impl->output = std::make_unique<::spdlog::logger>("finch", std::move(sink));
            impl->output->set_pattern("%v");
            impl->output->set_level(spd_level(level));
            impl->output->set_error_handler([state = impl.get()](const std::string &) {
                state->failed.store(true, std::memory_order_relaxed);
            });
        }
        return Output::success(std::unique_ptr<Logger>(new Logger(std::move(impl))));
    } catch (const ::spdlog::spdlog_ex &) {
        return Output::failure({"日志输出目标无法准入", "log.file"});
    } catch (const std::system_error &) {
        return Output::failure({"日志输出目标无法准入", "log.file"});
    }
}

bool Logger::enabled(Level level) const noexcept {
    return level >= state_->minimum && level < Level::off && !failed();
}

bool Logger::failed() const noexcept {
    return state_->failed.load(std::memory_order_relaxed);
}

void Logger::write(const Record &record) noexcept {
    if (!enabled(record.level)) {
        return;
    }
    try {
        const auto text = envelope(record).dump();
        if (text.size() + 1 > line_limit) {
            throw std::length_error("bounded log record");
        }
        state_->output->log(spd_level(record.level), "{}", text);
    } catch (...) {
        state_->failed.store(true, std::memory_order_relaxed);
    }
}

void Logger::write_metrics(const Snapshot &snapshot, std::uint64_t sample_id) noexcept {
    if (!enabled(Level::info)) {
        return;
    }
    try {
        Record record;
        record.index_version = snapshot.index.version;

        const auto number = [](std::uint64_t value) {
            return std::to_string(value);
        };
        const auto array = [&number](const auto &values) {
            Json result = Json::array();
            for (const auto value : values) {
                result.push_back(number(value));
            }
            return result;
        };

        // 每族单独生成一行，行超限或写入失败通过异常转为粘滞失败
        const auto emit = [&](const char *family, Json values) {
            if (!enabled(Level::info)) {
                return false;
            }
            auto out = envelope(record);
            out["event"] = "metrics_snapshot";
            out["metrics_schema_version"] = 2;
            out["sample_id"] = number(sample_id);
            out["metric_family"] = family;
            out["values"] = std::move(values);
            const auto text = out.dump();
            if (text.size() + 1 > line_limit) {
                throw std::length_error("bounded metrics record");
            }
            state_->output->log(spd_level(Level::info), "{}", text);
            return !failed();
        };

        const auto &c = snapshot.connections;
        if (!emit("connections",
                {{"accepted", number(c.accepted)},
                    {"rejected", number(c.rejected)},
                    {"admitted", number(c.admitted)},
                    {"closed", number(c.closed)},
                    {"active", number(c.active)}})) {
            return;
        }

        const auto &n = snapshot.network;
        if (!emit("network",
                {{"received_bytes", number(n.io.received_bytes)},
                    {"sent_bytes", number(n.io.sent_bytes)},
                    {"input_high_bytes", number(n.io.input_high_bytes)},
                    {"output_high_bytes", number(n.io.output_high_bytes)},
                    {"input_bytes", number(n.input_bytes)},
                    {"output_bytes", number(n.output_bytes)},
                    {"protocol_errors", number(n.protocol_errors)}})) {
            return;
        }

        if (!emit("requests",
                {{"by_type", array(snapshot.requests.by_type)},
                    {"responses", array(snapshot.requests.responses)},
                    {"drained", number(snapshot.requests.drained)}})) {
            return;
        }

        const auto &q = snapshot.queues;
        if (!emit("queues",
                {{"tasks", number(q.tasks)},
                    {"task_capacity", number(q.task_capacity)},
                    {"completions", number(q.completions)}})) {
            return;
        }

        const auto &w = snapshot.workers;
        if (!emit("workers",
                {{"count", number(w.count)},
                    {"busy", number(w.busy)},
                    {"succeeded", number(w.succeeded)},
                    {"failed", number(w.failed)}})) {
            return;
        }

        const auto latency = [&](const Latency &value) {
            return Json{{"count", number(value.count)},
                {"failures", number(value.failures)},
                {"sum_us", number(value.sum_us)},
                {"max_us", number(value.max_us)},
                {"buckets", array(value.buckets)},
                {"collection_failed", snapshot.queries.collection_failed}};
        };
        if (!emit("search", latency(snapshot.queries.search))) {
            return;
        }
        if (!emit("suggest", latency(snapshot.queries.suggest))) {
            return;
        }

        const auto &cache = snapshot.cache;
        if (!emit("cache",
                {{"hits", number(cache.hits)},
                    {"misses", number(cache.misses)},
                    {"evictions", number(cache.evictions)},
                    {"entries", number(cache.entries)},
                    {"bytes", number(cache.bytes)}})) {
            return;
        }

        if (!emit("index",
                {{"documents", number(snapshot.index.documents)},
                    {"terms", number(snapshot.index.terms)},
                    {"recommendation_terms", number(snapshot.index.recommendation_terms)}})) {
            return;
        }

        const auto &stop = snapshot.shutdown;
        (void)emit("shutdown",
            {{"started", stop.started},
                {"finished", stop.finished},
                {"elapsed_us", number(stop.elapsed_us)},
                {"drain_timeouts", number(stop.drain_timeouts)},
                {"drain_responses", number(stop.drain_responses)},
                {"stale_completions", number(stop.stale_completions)},
                {"discarded_completions", number(stop.discarded_completions)}});
    } catch (...) {
        state_->failed.store(true, std::memory_order_relaxed);
    }
}

void Logger::write_query(Record record, std::string_view body) noexcept {
    if (!enabled(record.level)) {
        return;
    }
    try {
        if (body.size() < 2 || body.size() > 1048576) {
            throw std::length_error("bounded result body");
        }
        const auto value = Json::parse(body, [](int depth, Json::parse_event_t, Json &) {
            if (depth > 64) {
                throw std::length_error("bounded result depth");
            }
            return true;
        });
        if (!value.is_object() || !value.contains("results") || !value["results"].is_array()) {
            throw std::invalid_argument("invalid result metadata");
        }
        record.result_count = value["results"].size();
        write(record);
    } catch (...) {
        state_->failed.store(true, std::memory_order_relaxed);
    }
}

} // namespace finch::observability
