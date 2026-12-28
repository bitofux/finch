/*
 * PROJECT : FINCH
 * FILE    : protocol_connection_core.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 单Reactor连接核心实现 
 */

#include <finch/server/protocol_connection_core.hpp>

#include <algorithm>
#include <cerrno>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include <finch/base/connection_identity.hpp>
#include <finch/base/sys_result.hpp>
#include <finch/io/deadline_queue.hpp>
#include <finch/io/deadline_timer.hpp>
#include <finch/io/epoll_ops.hpp>
#include <finch/io/unique_fd.hpp>
#include <finch/observability/logger.hpp>
#include <finch/protocol/connection.hpp>
#include <finch/protocol/frame_codec.hpp>
#include <finch/server/protocol_connection_config.hpp>
#include <finch/server/reactor_report.hpp>
#include <finch/server/search_job.hpp>
#include <finch/service/routed_payload.hpp>
#include <finch/service/search_service.hpp>
#include <finch/service/search_task.hpp>

namespace finch::server {

namespace {

// 只记录第一个非空错误，后续清理错误不覆盖首因
void first(std::error_code &destination, std::error_code error) noexcept {
    if (!destination && error) {
        destination = error;
    }
}

// 将当前异常转换为系统错误码
std::error_code exception_code() noexcept {
    try {
        throw;
    } catch (const std::system_error &error) {
        return error.code();
    } catch (const std::bad_alloc &) {
        return base::errno_code(ENOMEM);
    } catch (...) {
        return base::errno_code(EIO);
    }
}

// 饱和递增计数器
void increment_counter(std::size_t &value) noexcept {
    if (value != std::numeric_limits<std::size_t>::max()) {
        ++value;
    }
}

// 合并两个 I/O 统计，峰值取最大值
void merge_io(observability::ConnectionIo &into, const observability::ConnectionIo &from) noexcept {
    into.received_bytes = observability::add(into.received_bytes, from.received_bytes);
    into.sent_bytes = observability::add(into.sent_bytes, from.sent_bytes);
    into.input_high_bytes = std::max(into.input_high_bytes, from.input_high_bytes);
    into.output_high_bytes = std::max(into.output_high_bytes, from.output_high_bytes);
}

// 定时基础设施失败必须传播为 Reactor 首因，不能被连接局部处理吞掉
struct DeadlineFailure final : std::system_error {
    explicit DeadlineFailure(std::error_code error) : std::system_error(error) {}
};

io::DeadlineTime now() noexcept {
    return io::monotonic_now();
}

// 校验连接核心配置；非法配置在启动阶段拒绝
void validate_config(int epoll, int timer, const ProtocolConnectionConfig &config) {
    if (epoll < 0 || timer < 0) {
        throw std::invalid_argument{"invalid control fd"};
    }
    const auto wire_limit = protocol::frame_header_bytes + protocol::frame_max_body_bytes;
    if (!config.max_connections || config.max_connections > 65536 || config.max_body_bytes < 2
        || config.max_body_bytes > protocol::frame_max_body_bytes || !config.read_byte_budget
        || config.read_byte_budget > wire_limit || !config.write_byte_budget
        || config.write_byte_budget > wire_limit || !config.io_attempt_budget
        || config.io_attempt_budget > 1024 || config.idle_timeout_ms < 0
        || config.idle_timeout_ms > 86400000 || config.request_timeout_ms < 0
        || config.request_timeout_ms > 86400000) {
        throw std::invalid_argument{"invalid protocol connection configuration"};
    }
    (void)protocol::checked_output_watermarks(config.max_body_bytes, config.output);
}

} // namespace

/** @brief 拥有连接槽、身份表和固定配置；只由所属 I/O 线程访问。 */
class ProtocolConnectionCore::Impl final {
    struct Slot {
        std::unique_ptr<protocol::Connection> connection; // 当前连接，空表示槽未使用
        base::ConnectionRegistration registration{};      // 身份与 epoll token
        std::uint32_t mask = 0;                           // 当前 epoll 关注位
        bool runnable = false;                            // 本轮结束后仍需主动服务
        bool serviced = false;                            // 本轮是否已经处理过
        bool awaiting_completion = false;                 // 是否等待 worker 结果
        io::DeadlineTime deadline = 0;                    // 当前 idle/request 绝对期限，0 未启用
        protocol::Frame request_metadata{
            protocol::MessageType::ping, 0, 0, "{}"}; // 受信类型与关联号，供错误响应使用
    };

    std::vector<Slot> slots_;                  // 固定容量连接槽
    int epoll_;                                // 借用的 epoll fd
    int timer_;                                // 借用的 timerfd，覆盖本对象完整生命周期
    const ProtocolConnectionConfig &config_;   // 借用的固定配置
    ReactorReport &report_;                    // 借用的报告
    observability::ConnectionIo closed_io_;    // 已关闭连接累计 I/O
    io::DeadlineQueue deadlines_;              // key 为 slot 下标+1，每槽最多一个期限
    base::ConnectionIdentityTable identities_; // 连接身份表
    const std::atomic<std::int64_t> &drain_requested_; // 控制者发布的排空绝对截止点
    io::DeadlineTime drain_deadline_ = 0;      // 所属线程观察后的本核心排空截止点

    void log(observability::Event event,
        observability::Level level,
        base::ConnectionId identity,
        std::optional<std::uint64_t> request = {},
        observability::Code reason = observability::Code::ok,
        int native_error = 0) noexcept {
        if (!config_.logger) {
            return;
        }
        observability::Record record;
        record.level = level;
        record.module = observability::Module::reactor;
        record.event = event;
        record.code = reason;
        record.reactor_id = identity.reactor_id;
        record.connection_id = identity.slot_index;
        record.generation = identity.generation;
        record.request_id = request;
        record.index_version = config_.log_index_version;
        record.native_error = native_error;
        config_.logger->write(record);
    }

    void log_timeout(const Slot &slot) noexcept {
        const bool pending = slot.connection->request_pending();
        log(pending ? observability::Event::request_expired
                    : observability::Event::idle_expired,
            observability::Level::warn,
            slot.registration.identity,
            pending ? std::optional<std::uint64_t>(slot.request_metadata.request_id)
                    : std::nullopt,
            observability::Code::timeout,
            ETIMEDOUT);
    }

    // 撤销身份、移除 epoll、关闭连接并更新报告
    void drop(Slot &slot,
        std::error_code error = {},
        bool cleanup = false,
        observability::Code reason = observability::Code::ok) noexcept {
        const auto category = reason != observability::Code::ok ? reason
                              : error.value() == ETIMEDOUT      ? observability::Code::timeout
                              : error                           ? observability::Code::io_error
                                                                : observability::Code::ok;
        std::optional<std::uint64_t> request;
        if (slot.connection && slot.connection->request_pending()) {
            request = slot.request_metadata.request_id;
        }
        log(observability::Event::connection_closed,
            category == observability::Code::ok ? observability::Level::info
                                                : observability::Level::warn,
            slot.registration.identity,
            request,
            category,
            error.value());
        (void)deadlines_.erase(
            static_cast<std::uint64_t>(slot.registration.identity.slot_index) + 1);
        slot.deadline = 0;
        (void)identities_.retire(slot.registration.identity);
        first(report_.first_connection_error, error);
        auto &diagnostic = cleanup ? report_.cleanup_error : report_.first_connection_error;
        if (slot.connection->get() >= 0) {
            first(diagnostic, io::epoll_remove(epoll_, slot.connection->get()));
            first(diagnostic, slot.connection->close());
        }
        merge_io(closed_io_, slot.connection->io_stats());
        slot.connection.reset();
        slot.registration = {};
        slot.mask = 0;
        slot.runnable = false;
        slot.awaiting_completion = false;
        slot.request_metadata = protocol::Frame{protocol::MessageType::ping, 0, 0, "{}"};
        --report_.active;
        increment_counter(report_.dropped);
    }

    io::DeadlineTime deadline_after(std::int64_t duration) const {
        if (!duration) {
            return 0;
        }
        const auto current = now();
        const auto nanos = duration * 1000000;
        if (current > std::numeric_limits<io::DeadlineTime>::max() - nanos) {
            throw DeadlineFailure(base::errno_code(EOVERFLOW));
        }
        return current + nanos;
    }

    // 同时承担 idle 与 request 两种期限，重设时原位替换同一 slot 的旧条目
    void reset_deadline(Slot &slot, bool request) {
        const auto key = static_cast<std::uint64_t>(slot.registration.identity.slot_index) + 1;
        slot.deadline =
            deadline_after(request ? config_.request_timeout_ms : config_.idle_timeout_ms);
        if (!slot.deadline) {
            (void)deadlines_.erase(key);
            return;
        }
        if (deadlines_.upsert({key, slot.deadline}) != io::DeadlineUpdate::stored) {
            throw DeadlineFailure(base::errno_code(EIO));
        }
    }

    void time_out(Slot &slot) {
        increment_counter(
            slot.connection->request_pending() ? report_.request_timeouts : report_.idle_timeouts);
        log_timeout(slot);
        drop(slot, base::errno_code(ETIMEDOUT));
    }

    bool expire(Slot &slot) {
        if (!slot.deadline || slot.deadline > now()) {
            return false;
        }
        time_out(slot);
        return true;
    }

    void expire_due() {
        if (!deadlines_.size()) {
            return;
        }
        const auto current = now();
        // 一个条目对应一个活跃 slot，最多按固定容量扫描一轮
        for (std::size_t n = 0; n < config_.max_connections; ++n) {
            const auto due = deadlines_.pop_due(current);
            if (!due) {
                break;
            }
            if (due->key <= slots_.size()) {
                auto &slot = slots_[static_cast<std::size_t>(due->key - 1)];
                if (slot.connection) {
                    time_out(slot);
                }
            }
        }
    }

    void arm() {
        // 未请求排空且两项期限都关闭时保持 disarmed，不增加设时系统调用
        if (!config_.idle_timeout_ms && !config_.request_timeout_ms && !drain_deadline_) {
            return;
        }
        const auto next = deadlines_.next();
        auto when = next ? std::optional<io::DeadlineTime>(next->when) : std::nullopt;
        if (drain_deadline_ && (!when || drain_deadline_ < *when)) {
            when = drain_deadline_;
        }
        if (const auto error = io::arm_deadline_timer(timer_, when)) {
            throw DeadlineFailure(error);
        }
    }

    // 输出硬限拒绝时尝试一次固定 RESOURCE_LIMIT 错误响应
    protocol::QueueStop queue_response(Slot &slot, const protocol::Frame &response) {
        auto &connection = *slot.connection;
        const auto result = connection.queue_response(response).stop;
        if (result != protocol::QueueStop::output_limit) {
            if (result == protocol::QueueStop::queued) {
                const auto status = static_cast<std::size_t>(response.status);
                if (status < report_.response_statuses.size()) {
                    report_.response_statuses[status] =
                        observability::add(report_.response_statuses[status], 1);
                }
            }
            return result;
        }
        increment_counter(report_.output_limit_rejections);
        log(observability::Event::output_limited,
            observability::Level::warn,
            slot.registration.identity,
            slot.request_metadata.request_id,
            observability::Code::output_limit);
        try {
            const auto fallback = protocol::make_error_response(slot.request_metadata,
                protocol::ErrorStatus::resource_limit,
                config_.max_body_bytes);
            const auto *frame = std::get_if<protocol::Frame>(&fallback);
            if (frame && connection.queue_response(*frame).stop == protocol::QueueStop::queued) {
                auto &counter = report_.response_statuses[static_cast<std::size_t>(
                    protocol::ErrorStatus::resource_limit)];
                counter = observability::add(counter, 1);
                return protocol::QueueStop::queued;
            }
        } catch (...) {
            increment_counter(report_.output_limit_closes);
            throw;
        }
        increment_counter(report_.output_limit_closes);
        return protocol::QueueStop::output_limit;
    }

    struct Outcome {
        observability::Event event;   // 记录的事件
        observability::Level level;   // 记录级别
        observability::Code code;     // 记录错误分类
        protocol::ErrorStatus status; // 拒绝时的线上状态
    };

    static Outcome outcome(concurrency::TaskSubmitResult result) noexcept {
        using R = concurrency::TaskSubmitResult;
        using Ev = observability::Event;
        using Lv = observability::Level;
        using Cd = observability::Code;
        using St = protocol::ErrorStatus;
        switch (result) {
            case R::accepted:
                return {Ev::task_submitted, Lv::debug, Cd::ok, St::internal_error};
            case R::full:
                return {Ev::task_rejected, Lv::warn, Cd::queue_full, St::overloaded};
            case R::closed:
                return {Ev::task_rejected, Lv::warn, Cd::queue_closed, St::stopping};
            default:
                return {Ev::task_rejected, Lv::warn, Cd::invalid_task, St::internal_error};
        }
    }

    // 响应入队；失败则关闭连接并返回 false
    bool respond(Slot &slot, const protocol::Frame *frame) {
        const auto queued =
            frame ? queue_response(slot, *frame) : protocol::QueueStop::protocol_error;
        if (queued == protocol::QueueStop::queued) {
            return true;
        }
        drop(slot,
            base::errno_code(queued == protocol::QueueStop::output_limit ? EMSGSIZE : EPROTO));
        return false;
    }

    bool respond_error(Slot &slot, const protocol::Frame &request, protocol::ErrorStatus status) {
        const auto response =
            protocol::make_error_response(request, status, config_.max_body_bytes);
        return respond(slot, std::get_if<protocol::Frame>(&response));
    }

    // 将 SEARCH/SUGGEST 交给提交者；返回 false 表示连接已关闭
    bool submit(Slot &slot, protocol::Frame &request) {
        const protocol::Frame metadata{request.message_type, 0, request.request_id, "{}"};
        auto created = service::SearchTask::create(request, config_.max_body_bytes);
        auto *payload = std::get_if<service::SearchTask>(&created);
        if (!payload) {
            drop(slot, base::errno_code(EPROTO));
            return false;
        }
        auto routed = service::RoutedSearchTask::create(slot.registration.identity, *payload);
        auto *routed_task = std::get_if<service::RoutedSearchTask>(&routed);
        if (!routed_task) {
            drop(slot, base::errno_code(EPROTO));
            return false;
        }
        auto source = std::make_unique<service::RoutedSearchTask>(std::move(*routed_task));
        const auto submitted = config_.request_submitter->try_submit(source);
        const bool accepted = submitted == concurrency::TaskSubmitResult::accepted;
        if (accepted != !source) {
            drop(slot, base::errno_code(EPROTO));
            return false;
        }
        const auto result = outcome(submitted);
        log(result.event,
            result.level,
            slot.registration.identity,
            metadata.request_id,
            result.code);
        if (accepted) {
            slot.awaiting_completion = true;
            return true;
        }
        return respond_error(slot, metadata, result.status);
    }

    // PING、SERVER_INFO 和非法请求在 Reactor 内直接响应
    bool reply_inline(Slot &slot, const protocol::ReadResult &read) {
        const auto &request = *read.request;
        using protocol::MessageType;
        if (read.body_error || request.message_type != MessageType::ping) {
            bool server_info = false;
            if (!read.body_error && request.message_type == MessageType::server_info_request
                && (config_.service_info || !config_.server_info_body.empty())) {
                const auto parsed = nlohmann::json::parse(request.body, nullptr, false);
                server_info = !parsed.is_discarded() && parsed.is_object() && parsed.empty();
            }
            if (!server_info) {
                return respond_error(slot,
                    request,
                    read.body_error == protocol::ProtocolError::json_depth
                        ? protocol::ErrorStatus::resource_limit
                        : protocol::ErrorStatus::invalid_request);
            }
            std::string dynamic;
            std::string_view body = config_.server_info_body;
            if (config_.service_info != nullptr) {
                dynamic = config_.service_info->server_info();
                body = dynamic;
            }
            const auto response =
                protocol::make_response(request, body, config_.max_body_bytes);
            if (std::holds_alternative<protocol::ProtocolError>(response)) {
                return respond_error(slot, request, protocol::ErrorStatus::resource_limit);
            }
            return respond(slot, std::get_if<protocol::Frame>(&response));
        }
        const auto response = protocol::make_response(request, "{}", config_.max_body_bytes);
        return respond(slot, std::get_if<protocol::Frame>(&response));
    }

    void count_request(Slot &slot, const protocol::ReadResult &read) {
        increment_counter(report_.requests);
        const auto kind = static_cast<std::size_t>(read.request->message_type);
        if (kind >= 1 && kind <= report_.request_types.size()) {
            report_.request_types[kind - 1] =
                observability::add(report_.request_types[kind - 1], 1);
        }
        if (read.body_error) {
            report_.protocol_errors = observability::add(report_.protocol_errors, 1);
        }
        slot.request_metadata.message_type = read.request->message_type;
        slot.request_metadata.request_id = read.request->request_id;
        reset_deadline(slot, true);
        log(observability::Event::request_received,
            observability::Level::debug,
            slot.registration.identity,
            read.request->request_id);
    }

    // 读阶段；返回 false 表示连接已关闭
    bool read_phase(Slot &slot) {
        auto &connection = *slot.connection;
        auto read = connection.read_request(config_.read_byte_budget, config_.io_attempt_budget);
        if (read.stop == protocol::ReadStop::request) {
            count_request(slot, read);
            const auto type = read.request->message_type;
            const bool to_worker = !read.body_error && config_.request_submitter
                                   && (type == protocol::MessageType::search_request
                                       || type == protocol::MessageType::suggest_request);
            if (!(to_worker ? submit(slot, *read.request) : reply_inline(slot, read))) {
                return false;
            }
        } else if (read.stop == protocol::ReadStop::budget_exhausted) {
            slot.runnable = true;
        } else if (read.stop != protocol::ReadStop::would_block) {
            const bool framing = read.stop == protocol::ReadStop::header_error
                                 || read.stop == protocol::ReadStop::truncated;
            if (framing) {
                report_.protocol_errors = observability::add(report_.protocol_errors, 1);
            }
            drop(slot,
                read.error,
                false,
                framing ? observability::Code::protocol_error : observability::Code::ok);
            return false;
        }
        if (read.bytes && !connection.request_pending()) {
            reset_deadline(slot, false);
        }
        return true;
    }

    // 写阶段；返回 false 表示连接已关闭
    bool write_phase(Slot &slot) {
        auto &connection = *slot.connection;
        if (!connection.needs_write()) {
            return true;
        }
        const auto write =
            connection.flush_output(config_.write_byte_budget, config_.io_attempt_budget);
        const bool pending = write.stop == protocol::WriteStop::would_block
                             || write.stop == protocol::WriteStop::budget_exhausted;
        // 非阻塞 send 和有限预算仍可能跨过期限，排空/finish 前再按同钟裁决
        if ((pending || write.stop == protocol::WriteStop::drained) && expire(slot)) {
            return false;
        }
        if (write.stop != protocol::WriteStop::drained) {
            if (pending) {
                return true;
            }
            drop(slot, write.error);
            return false;
        }
        // send 可能跨过排空截止点；先按同一时钟裁决，不把超期输出计为排空成功
        observe_drain();
        if (!slot.connection) {
            return false;
        }
        if (!connection.finish_request()) {
            drop(slot, base::errno_code(EIO));
            return false;
        }
        increment_counter(report_.responses);
        if (drain_deadline_) {
            increment_counter(report_.drain_responses);
            drop(slot);
            return false; // 不交付已缓冲的后续帧
        }
        reset_deadline(slot, false);
        slot.runnable = connection.buffered_bytes() != 0;
        return true;
    }

    // 输出未空时只订阅 OUT；等待结果或背压时暂停 IN/RDHUP
    bool update_interest(Slot &slot) {
        auto &connection = *slot.connection;
        const std::uint32_t mask = connection.needs_write() ? static_cast<std::uint32_t>(EPOLLOUT)
                                   : (slot.awaiting_completion || connection.output_backpressured())
                                       ? 0U
                                       : static_cast<std::uint32_t>(EPOLLIN | EPOLLRDHUP);
        if (mask == slot.mask) {
            return true;
        }
        if (const auto error =
                io::epoll_modify(epoll_, connection.get(), mask, slot.registration.poll_token)) {
            drop(slot, error);
            return false;
        }
        slot.mask = mask;
        return true;
    }

    void service(Slot &slot) {
        observe_drain();
        if (!slot.connection || expire(slot)) {
            return;
        }
        slot.serviced = true;
        slot.runnable = false;
        try {
            if (!slot.connection->request_pending() && !read_phase(slot)) {
                return;
            }
            // 读/提交/编码都可能消耗时间，开始发送前再次裁决排空与请求期限
            observe_drain();
            if (!slot.connection || expire(slot)) {
                return;
            }
            if (write_phase(slot)) {
                update_interest(slot);
            }
        } catch (const DeadlineFailure &) {
            throw;
        } catch (...) {
            drop(slot, exception_code());
        }
    }

public:
    Impl(int epoll,
        int timer,
        const ProtocolConnectionConfig &config,
        ReactorReport &report,
        const std::atomic<std::int64_t> &drain_requested)
        : slots_(config.max_connections), epoll_(epoll), timer_(timer), config_(config),
          report_(report), deadlines_(config.max_connections),
          identities_(config.reactor_id, config.max_connections),
          drain_requested_(drain_requested) {}

    // 只由所属 I/O 线程观察排空截止点；首次关闭空闲/半包，过期时关闭 pending
    void observe_drain() {
        const auto requested = drain_requested_.load();
        if (requested <= 0) {
            return;
        }
        const bool beginning = !drain_deadline_;
        if (!drain_deadline_ || requested < drain_deadline_) {
            drain_deadline_ = requested;
        }
        report_.drain_started = true;
        report_.state = ReactorState::draining;
        const bool expired = now() >= drain_deadline_;
        if (!beginning && !expired) {
            return;
        }
        for (auto &slot : slots_) {
            if (!slot.connection) {
                continue;
            }
            if (!expired && !(beginning && !slot.connection->request_pending())) {
                continue;
            }
            if (expired && slot.connection->request_pending()) {
                increment_counter(report_.drain_timeouts);
            }
            drop(slot);
        }
    }

    bool drained() {
        observe_drain();
        return drain_deadline_ && !report_.active;
    }

    void admit(io::UniqueFd &source) {
        auto slot = std::find_if(slots_.begin(), slots_.end(), [](const Slot &value) {
            return !value.connection;
        });
        if (slot == slots_.end()) {
            increment_counter(report_.rejected);
            first(report_.cleanup_error, source.close());
            return;
        }
        // 接纳期限在接管/注册前计算，溢出时源仍由调用者清理
        const auto idle_deadline = deadline_after(config_.idle_timeout_ms);
        auto connection = std::make_unique<protocol::Connection>(
            std::move(source), config_.max_body_bytes, 0, config_.output);
        const auto slot_index = static_cast<std::size_t>(slot - slots_.begin());
        const auto issued = identities_.activate(slot_index);
        const auto *registration = std::get_if<base::ConnectionRegistration>(&issued);
        if (!registration) {
            const auto error = std::get<base::IdentityError>(issued);
            throw std::system_error(
                base::errno_code(error == base::IdentityError::generation_exhausted
                                         || error == base::IdentityError::token_exhausted
                                     ? EOVERFLOW
                                     : EIO));
        }
        const std::uint32_t mask = static_cast<std::uint32_t>(EPOLLIN | EPOLLRDHUP);
        if (const auto error =
                io::epoll_add(epoll_, connection->get(), mask, registration->poll_token)) {
            (void)identities_.retire(registration->identity);
            first(report_.cleanup_error, connection->close());
            throw std::system_error(error);
        }
        slot->connection = std::move(connection);
        slot->registration = *registration;
        slot->mask = mask;
        slot->runnable = false;
        slot->serviced = false;
        slot->awaiting_completion = false;
        slot->deadline = 0;
        increment_counter(report_.admitted);
        increment_counter(report_.active);
        log(observability::Event::connection_opened,
            observability::Level::info,
            slot->registration.identity);
        slot->deadline = idle_deadline;
        if (idle_deadline
            && deadlines_.upsert(
                   {static_cast<std::uint64_t>(slot->registration.identity.slot_index) + 1,
                       idle_deadline})
                   != io::DeadlineUpdate::stored) {
            throw DeadlineFailure(base::errno_code(EIO));
        }
    }

    bool prepare_round() {
        observe_drain();
        expire_due();
        bool scheduled = false;
        for (auto &slot : slots_) {
            slot.serviced = false;
        }
        for (auto &slot : slots_) {
            if (slot.connection && slot.runnable) {
                service(slot);
                scheduled = true;
            }
        }
        arm();
        return scheduled;
    }

    void check_deadlines() {
        observe_drain();
        expire_due();
        arm();
    }

    void dispatch(std::uint64_t token, std::uint32_t events) {
        const auto identity = identities_.lookup(token);
        if (!identity) {
            return;
        }
        if (identity->slot_index >= slots_.size()) {
            return;
        }
        auto &slot = slots_[identity->slot_index];
        if (slot.connection && slot.registration.identity == *identity && !slot.serviced) {
            if (slot.awaiting_completion && (events & (EPOLLHUP | EPOLLERR))) {
                drop(slot, base::errno_code(ECONNRESET));
            } else {
                service(slot);
            }
        }
    }

    void complete(const service::RoutedCompletion &result) {
        observe_drain();
        increment_counter(report_.completion_received);
        const auto identity = result.route();
        const auto *payload = result.payload();
        if (!identities_.matches(identity)) {
            increment_counter(report_.completion_stale);
            std::optional<std::uint64_t> request_id;
            if (payload && payload->frame()) {
                request_id = payload->frame()->request_id;
            }
            log(observability::Event::completion_stale,
                observability::Level::warn,
                identity,
                request_id,
                observability::Code::stale_identity);
            return;
        }
        if (!payload || !payload->frame()) {
            increment_counter(report_.completion_rejected);
            return;
        }
        auto &slot = slots_[identity.slot_index];
        if (!slot.connection || slot.registration.identity != identity || !slot.awaiting_completion
            || !slot.connection->request_pending()) {
            increment_counter(report_.completion_rejected);
            return;
        }
        try {
            // completion 即使先于 timer 通知被处理，也不能应用已到期请求
            if (expire(slot)) {
                increment_counter(report_.completion_rejected);
                return;
            }
            const auto queued = queue_response(slot, *payload->frame());
            if (queued != protocol::QueueStop::queued) {
                increment_counter(report_.completion_rejected);
                if (queued == protocol::QueueStop::output_limit) {
                    drop(slot, base::errno_code(EMSGSIZE));
                }
                return;
            }
        } catch (const DeadlineFailure &) {
            increment_counter(report_.completion_rejected);
            throw;
        } catch (...) {
            increment_counter(report_.completion_rejected);
            drop(slot, exception_code());
            return;
        }
        slot.awaiting_completion = false;
        increment_counter(report_.completion_applied);
        log(observability::Event::completion_applied,
            observability::Level::debug,
            identity,
            payload->frame()->request_id);
        service(slot);
    }

    void observe_metrics() noexcept {
        report_.io = closed_io_;
        report_.input_bytes = 0;
        report_.output_bytes = 0;
        for (const auto &slot : slots_) {
            if (!slot.connection) {
                continue;
            }
            merge_io(report_.io, slot.connection->io_stats());
            report_.input_bytes = observability::add(
                report_.input_bytes, static_cast<std::uint64_t>(slot.connection->buffered_bytes()));
            report_.output_bytes = observability::add(
                report_.output_bytes, static_cast<std::uint64_t>(slot.connection->output_bytes()));
        }
    }

    void close() noexcept {
        for (auto &slot : slots_) {
            if (slot.connection) {
                drop(slot, {}, true);
            }
        }
    }
};

ProtocolConnectionCore::ProtocolConnectionCore(int epoll,
    int timer,
    const ProtocolConnectionConfig &config,
    ReactorReport &report,
    const std::atomic<std::int64_t> &drain_requested) {
    validate_config(epoll, timer, config);
    impl_ = std::make_unique<Impl>(epoll, timer, config, report, drain_requested);
}

ProtocolConnectionCore::~ProtocolConnectionCore() noexcept = default;

bool ProtocolConnectionCore::drained() {
    return impl_->drained();
}

void ProtocolConnectionCore::admit(io::UniqueFd &source) {
    impl_->admit(source);
}

bool ProtocolConnectionCore::prepare_round() {
    return impl_->prepare_round();
}

void ProtocolConnectionCore::check_deadlines() {
    impl_->check_deadlines();
}

void ProtocolConnectionCore::dispatch(std::uint64_t token, std::uint32_t events) {
    impl_->dispatch(token, events);
}

void ProtocolConnectionCore::complete(const service::RoutedCompletion &result) {
    impl_->complete(result);
}

void ProtocolConnectionCore::observe_metrics() noexcept {
    impl_->observe_metrics();
}

void ProtocolConnectionCore::close() noexcept {
    impl_->close();
}

} // namespace finch::server
