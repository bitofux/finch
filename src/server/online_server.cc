/*
 * PROJECT : FINCH
 * FILE    : online_server.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 单 Reactor 在线服务实现
 */

#include <finch/server/online_server.hpp>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <limits>
#include <memory>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <new>
#include <stdexcept>
#include <string>
#include <sys/epoll.h>
#include <system_error>
#include <utility>
#include <variant>

#include <finch/base/sys_result.hpp>
#include <finch/io/deadline_timer.hpp>
#include <finch/io/epoll_ops.hpp>
#include <finch/io/eventfd_wakeup.hpp>
#include <finch/io/signalfd_source.hpp>
#include <finch/io/unique_fd.hpp>
#include <finch/protocol/frame_codec.hpp>
#include <finch/server/completion_wakeup.hpp>
#include <finch/server/protocol_connection_core.hpp>
#include <finch/server/search_job.hpp>

namespace finch::server {

namespace {

// 将异常映射为系统错误码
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

// 校验配置；非法配置在资源创建前拒绝
void validate(const OnlineServerConfig &config) {
    const auto &listen = config.listen;
    const auto &connection = config.connection;
    const auto wire_limit =
        protocol::frame_header_bytes + protocol::frame_max_body_bytes;
    if (!config.workers || config.workers > 64 || !config.task_capacity
        || config.task_capacity > 1024 || !config.completion_capacity
        || config.completion_capacity > 65536 || !config.completion_budget
        || config.completion_budget > 1024 || connection.request_submitter
        || connection.reactor_id != 0 || connection.logger
        || connection.service_info
        || (config.reactor.reload_signal && !config.reactor.termination_signals)
        || connection.log_index_version || !config.reactor.accept_attempt_budget
        || config.reactor.accept_attempt_budget > 1024 || listen.backlog <= 0
        || (listen.family != io::IpFamily::v4 && listen.family != io::IpFamily::v6)
        || listen.address.empty() || listen.address.size() >= INET6_ADDRSTRLEN
        || listen.address.find('\0') != listen.address.npos || !connection.max_connections
        || connection.max_connections > 65536 || connection.max_body_bytes < 2
        || connection.max_body_bytes > protocol::frame_max_body_bytes
        || !connection.io_attempt_budget || connection.io_attempt_budget > 1024
        || !connection.read_byte_budget || connection.read_byte_budget > wire_limit
        || !connection.write_byte_budget || connection.write_byte_budget > wire_limit
        || connection.idle_timeout_ms < 0 || connection.idle_timeout_ms > 86400000
        || connection.request_timeout_ms < 0 || connection.request_timeout_ms > 86400000) {
        throw std::invalid_argument{"invalid online server configuration"};
    }
    std::array<char, INET6_ADDRSTRLEN> text{};
    std::memcpy(text.data(), listen.address.data(), listen.address.size());
    std::array<unsigned char, 16> address{};
    if (::inet_pton(listen.family == io::IpFamily::v4 ? AF_INET : AF_INET6,
            text.data(),
            address.data())
        != 1) {
        throw std::invalid_argument{"invalid server address"};
    }
    (void)protocol::checked_output_watermarks(
        connection.max_body_bytes, connection.output);
}

// 把 Reactor 报告折算进对外指标
void fill_reactor_metrics(
    observability::Snapshot &out, const ReactorReport &report) noexcept {
    auto &connections = out.connections;
    connections.admitted = observability::add(
        connections.admitted, static_cast<std::uint64_t>(report.admitted));
    connections.rejected = observability::add(
        connections.rejected, static_cast<std::uint64_t>(report.rejected));
    connections.closed = observability::add(
        connections.closed, static_cast<std::uint64_t>(report.dropped));
    connections.active = observability::add(
        connections.active, static_cast<std::uint64_t>(report.active));

    auto &io = out.network.io;
    io.received_bytes = observability::add(io.received_bytes, report.io.received_bytes);
    io.sent_bytes = observability::add(io.sent_bytes, report.io.sent_bytes);
    io.input_high_bytes = std::max(io.input_high_bytes, report.io.input_high_bytes);
    io.output_high_bytes = std::max(io.output_high_bytes, report.io.output_high_bytes);
    out.network.input_bytes =
        observability::add(out.network.input_bytes, report.input_bytes);
    out.network.output_bytes =
        observability::add(out.network.output_bytes, report.output_bytes);
    out.network.protocol_errors =
        observability::add(out.network.protocol_errors, report.protocol_errors);

    for (std::size_t i = 0; i < out.requests.by_type.size(); ++i) {
        out.requests.by_type[i] =
            observability::add(out.requests.by_type[i], report.request_types[i]);
    }
    for (std::size_t i = 0; i < out.requests.responses.size(); ++i) {
        out.requests.responses[i] =
            observability::add(out.requests.responses[i], report.response_statuses[i]);
    }
    out.requests.drained = observability::add(
        out.requests.drained, static_cast<std::uint64_t>(report.responses));
    out.shutdown.drain_timeouts = observability::add(
        out.shutdown.drain_timeouts, static_cast<std::uint64_t>(report.drain_timeouts));
    out.shutdown.drain_responses = observability::add(
        out.shutdown.drain_responses, static_cast<std::uint64_t>(report.drain_responses));
    out.shutdown.stale_completions = observability::add(
        out.shutdown.stale_completions, static_cast<std::uint64_t>(report.completion_stale));
    out.shutdown.discarded_completions = observability::add(
        out.shutdown.discarded_completions,
        static_cast<std::uint64_t>(report.completion_discarded));
}

} // namespace

struct OnlineServer::Impl {
    observability::QueryCounters queries; // 独占查询统计，先于服务析构
    std::unique_ptr<service::SearchService> service; // 独占只读搜索服务
    std::atomic<int> publication_error{0}; // worker 发布/通知首因
    ProtocolConnectionConfig connection; // 拥有配置字符串，覆盖 Core 借用
    OnlineReactorConfig reactor_config; // 单 Reactor 接入策略
    OnlineServerReport totals; // 创建线程串行维护的报告
    std::atomic<std::int64_t> drain_deadline{0}; // 创建线程发布的排空绝对截止点
    io::Listener listener; // 独占监听 fd
    io::UniqueFd epoll; // 独占 epoll fd
    io::UniqueFd wakeup; // 独占 Completion eventfd
    io::UniqueFd timer; // 独占连接期限 timerfd
    io::UniqueFd termination; // 可选终止信号 signalfd
    bool listener_registered = false; // Listener 是否已加入 epoll
    bool wakeup_registered = false; // eventfd 是否已加入 epoll
    bool timer_registered = false; // timerfd 是否已加入 epoll
    bool termination_registered = false; // signalfd 是否已加入 epoll
    std::size_t reload_requests = 0; // 创建线程累计的 SIGUSR1 通知，take 后清零
    int shutdown_signal = 0; // 首个收到的 SIGINT/SIGTERM，0 表示尚未收到
    std::chrono::steady_clock::time_point shutdown_begin{}; // 开始关闭的时间点
    std::uint64_t shutdown_us = 0; // 完整关闭屏障耗时微秒
    bool shutdown_started = false; // 是否已进入立即停止或优雅排空
    std::unique_ptr<service::CompletionQueue> completions; // 有界结果队列
    std::unique_ptr<Submitter> submitter; // Reactor 提交适配器
    std::unique_ptr<concurrency::WorkerPool> pool; // 固定 worker 池
    std::unique_ptr<ProtocolConnectionCore> core; // 连接核心
    std::size_t worker_count = 0; // 固定 worker 数
    std::size_t completion_budget = 16; // 每轮应用结果上限

    explicit Impl(std::unique_ptr<service::SearchService> owned)
        : service(std::move(owned)) {}

    void begin_shutdown() noexcept {
        if (!shutdown_started) {
            shutdown_begin = std::chrono::steady_clock::now();
            shutdown_started = true;
        }
    }

    void record(std::error_code error) {
        if (error && !totals.first_error) {
            totals.first_error = error;
            totals.reactor.first_error = error;
        }
    }

    void cleanup(std::error_code error) noexcept {
        if (error && !totals.reactor.cleanup_error) {
            totals.reactor.cleanup_error = error;
        }
    }

    void release_fd(io::UniqueFd &fd, bool &registered) noexcept {
        if (registered) {
            cleanup(io::epoll_remove(epoll.get(), fd.get()));
            registered = false;
        }
        cleanup(fd.close());
    }

    void close_listener() noexcept {
        if (listener_registered) {
            cleanup(io::epoll_remove(epoll.get(), listener.get()));
            listener_registered = false;
        }
        cleanup(listener.close());
    }

    static io::UniqueFd take(io::FdResult result) {
        if (const auto *error = std::get_if<std::error_code>(&result)) {
            throw std::system_error(*error);
        }
        return std::move(std::get<io::UniqueFd>(result));
    }

    void register_control(io::UniqueFd &fd, bool &registered) {
        if (const auto error = io::epoll_add(epoll.get(),
                fd.get(),
                static_cast<std::uint32_t>(EPOLLIN),
                0)) {
            throw std::system_error(error);
        }
        registered = true;
    }

    void initialize(const OnlineServerConfig &config) {
        worker_count = config.workers;
        completion_budget = config.completion_budget;
        reactor_config = config.reactor;
        connection = config.connection;
        connection.reactor_id = 0;
        connection.output =
            protocol::checked_output_watermarks(connection.max_body_bytes, connection.output);
        connection.server_info_body.clear();
        connection.service_info = service.get();
        connection.logger = config.logger;
        connection.log_index_version = service->index_version();
        connection.request_submitter = nullptr;

        submitter = std::make_unique<Submitter>(
            *service, publication_error, config.logger, queries);
        connection.request_submitter = submitter.get();

        completions = std::make_unique<service::CompletionQueue>(
            0, config.completion_capacity);
        // signalfd 预检和固定网络资源先于 worker 创建
        if (reactor_config.termination_signals) {
            termination = take(io::create_termination_signalfd(reactor_config.reload_signal));
        }
        epoll = take(io::create_epoll());
        wakeup = take(io::create_eventfd_wakeup());
        timer = take(io::create_deadline_timer());
        register_control(wakeup, wakeup_registered);
        register_control(timer, timer_registered);
        if (termination) {
            register_control(termination, termination_registered);
        }

        core = std::make_unique<ProtocolConnectionCore>(
            epoll.get(), timer.get(), connection, totals.reactor, drain_deadline);
        pool = std::make_unique<concurrency::WorkerPool>(
            config.workers, config.task_capacity);
        submitter->bind(CompletionTarget{completions.get(), wakeup.get()}, pool.get());

        auto created = io::Listener::create(config.listen);
        if (auto *error = std::get_if<std::error_code>(&created)) {
            throw std::system_error(*error);
        }
        listener = std::move(std::get<io::Listener>(created));
        if (const auto error = io::epoll_add(epoll.get(),
                listener.get(),
                static_cast<std::uint32_t>(EPOLLIN),
                0)) {
            throw std::system_error(error);
        }
        listener_registered = true;
        totals.reactor.state = ReactorState::running;
    }

    void controls() {
        const auto notification = io::drain_eventfd(wakeup.get());
        if (notification.state == io::EventFdDrainState::failed) {
            throw std::system_error(notification.error);
        }
        const auto time = io::drain_deadline_timer(timer.get());
        if (time.state == io::TimerDrainState::failed) {
            throw std::system_error(time.error);
        }
        if (termination) {
            const auto signals = io::drain_termination_signalfd(
                termination.get(), io::signalfd_attempt_limit, reactor_config.reload_signal);
            if (signals.state == io::SignalFdDrainState::failed) {
                throw std::system_error(signals.error);
            }
            reload_requests = static_cast<std::size_t>(observability::add(
                reload_requests, static_cast<std::uint64_t>(signals.reload_records)));
            if (!shutdown_signal) {
                shutdown_signal = signals.signal_number;
            }
        }
    }

    void accept_connections() {
        std::size_t attempts = 0;
        while (attempts < reactor_config.accept_attempt_budget) {
            io::UniqueFd source;
            const auto batch = listener.accept_into(
                &source, 1, reactor_config.accept_attempt_budget - attempts);
            attempts += batch.attempts;
            if (!source) {
                if (batch.stop == io::AcceptStop::error) {
                    throw std::system_error(batch.error);
                }
                break;
            }
            increment_counter(totals.accepted);
            if (reactor_config.tcp_no_delay) {
                const int enabled = 1;
                if (::setsockopt(source.get(), IPPROTO_TCP, TCP_NODELAY, &enabled,
                        sizeof(enabled))) {
                    const auto error = base::errno_code(errno);
                    increment_counter(totals.rejected);
                    cleanup(source.close());
                    throw std::system_error(error);
                }
            }
            increment_counter(totals.reactor.received);
            try {
                core->admit(source);
            } catch (...) {
                increment_counter(totals.reactor.rejected);
                cleanup(source.close());
                throw;
            }
        }
    }

    struct Wait {
        std::array<epoll_event, 64> events{}; // 本批 epoll 事件
        int count = 0;                        // 有效事件数
    };

    void check_publication() const {
        if (const auto value = publication_error.load()) {
            throw std::system_error(base::errno_code(value));
        }
    }

    // 等待一批事件；有主动工作或待应用结果时不阻塞
    bool wait(int timeout_ms, bool scheduled, Wait &out) {
        const bool pending = completions->status().size != 0;
        out.count = ::epoll_wait(epoll.get(),
            out.events.data(),
            static_cast<int>(out.events.size()),
            scheduled || pending ? 0 : timeout_ms);
        if (out.count < 0) {
            if (errno == EINTR) {
                return false;
            }
            throw std::system_error(base::errno_code(errno));
        }
        if (out.count > static_cast<int>(out.events.size())) {
            throw std::system_error(base::errno_code(EIO));
        }
        return true;
    }

    // 控制源共享 token 0；连接使用非零 token
    static bool control_ready(const Wait &waited) {
        bool ready = false;
        for (int i = 0; i < waited.count; ++i) {
            const auto &event = waited.events[static_cast<std::size_t>(i)];
            if (event.data.u64 != 0) {
                continue;
            }
            if (event.events & (EPOLLERR | EPOLLHUP)) {
                throw std::system_error(base::errno_code(EIO));
            }
            ready = true;
        }
        return ready;
    }

    void apply_completions() {
        for (std::size_t n = 0; n < completion_budget; ++n) {
            auto result = completions->try_pop();
            if (!result) {
                break;
            }
            core->complete(*result);
        }
    }

    void step(int timeout_ms) {
        check_publication();
        controls();
        if (shutdown_signal && !shutdown_started) {
            return; // 报告首信号，不替应用选择停止或排空策略
        }

        const bool scheduled = core->prepare_round();
        if (core->drained()) {
            return;
        }
        Wait waited;
        if (!wait(timeout_ms, scheduled, waited)) {
            return;
        }

        core->check_deadlines();
        const bool control = control_ready(waited);
        controls();
        if (shutdown_signal && !shutdown_started) {
            return;
        }
        apply_completions();
        check_publication();

        if (control && listener.get() >= 0 && !shutdown_started) {
            accept_connections();
        }
        for (int i = 0; i < waited.count; ++i) {
            const auto &event = waited.events[static_cast<std::size_t>(i)];
            if (event.data.u64 != 0) {
                core->dispatch(event.data.u64, event.events);
            }
        }
        core->check_deadlines();
        core->observe_metrics();
    }

    std::error_code stop() {
        if (totals.stopped) {
            return totals.first_error;
        }
        begin_shutdown();
        close_listener();
        totals.reactor.state = ReactorState::quiescing;
        totals.reactor.stop_requested = true;

        if (pool) {
            pool->request_stop();
        }
        if (completions) {
            completions->close();
        }
        if (core) {
            core->close();
            core->observe_metrics();
        }
        // 同一线程不再提交或发布，先永久关闭加载入口并 join 加载线程
        service->stop_loading();
        if (pool) {
            pool->join();
        }
        if (const auto value = publication_error.load()) {
            record(base::errno_code(value));
        }
        if (submitter) {
            submitter->bind({nullptr, -1}, nullptr);
        }
        if (completions) {
            while (auto result = completions->try_pop()) {
                increment_counter(totals.reactor.completion_discarded);
            }
        }
        core.reset();
        release_fd(termination, termination_registered);
        release_fd(timer, timer_registered);
        release_fd(wakeup, wakeup_registered);
        cleanup(epoll.close());
        record(totals.reactor.cleanup_error);
        totals.reactor.state = ReactorState::stopped;
        totals.stopped = true;
        shutdown_us =
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - shutdown_begin)
                                           .count());
        return totals.first_error;
    }
};

OnlineServer::OnlineServer(std::unique_ptr<Impl> state) noexcept
    : state_(std::move(state)) {}

OnlineServer::~OnlineServer() noexcept {
    if (state_) {
        try {
            const auto ignored = state_->stop();
            (void)ignored;
        } catch (...) {
            std::terminate();
        }
    }
}

base::SysResult<std::unique_ptr<OnlineServer>> OnlineServer::create(
    std::unique_ptr<service::SearchService> service, OnlineServerConfig config) {
    if (!service) {
        return base::errno_code(EINVAL);
    }
    std::unique_ptr<Impl> state;
    try {
        validate(config);
        state = std::make_unique<Impl>(std::move(service));
        state->initialize(config);
        return std::unique_ptr<OnlineServer>{new OnlineServer(std::move(state))};
    } catch (const std::invalid_argument &) {
        if (state) {
            const auto ignored = state->stop();
            (void)ignored;
        }
        return base::errno_code(EINVAL);
    } catch (...) {
        const auto error = exception_code();
        if (state) {
            const auto ignored = state->stop();
            (void)ignored;
        }
        return error;
    }
}

std::uint16_t OnlineServer::port() const noexcept {
    return state_->listener.port();
}

int OnlineServer::shutdown_signal() const noexcept {
    return state_->shutdown_signal;
}

std::error_code OnlineServer::run_once(int timeout_ms) {
    if (state_->totals.stopped) {
        return state_->totals.first_error;
    }
    if (timeout_ms < 0 || timeout_ms > 100) {
        return base::errno_code(EINVAL);
    }
    if (const auto value = state_->publication_error.load()) {
        state_->record(base::errno_code(value));
    }
    if (state_->totals.first_error) {
        return state_->stop();
    }
    try {
        state_->step(timeout_ms);
    } catch (...) {
        state_->record(exception_code());
        return state_->stop();
    }
    return {};
}

std::size_t OnlineServer::take_reload_requests() noexcept {
    return std::exchange(state_->reload_requests, 0);
}

std::error_code OnlineServer::stop() {
    return state_->stop();
}

base::Result<snapshot::SnapshotLoadRequest> OnlineServer::snapshot_request(
    std::uint64_t version) const {
    return state_->service->candidate_request(version);
}

bool OnlineServer::snapshot_compatible(
    const snapshot::SnapshotHandle &candidate) const noexcept {
    return state_->service->compatible(candidate);
}

snapshot::SnapshotLoadSubmit OnlineServer::try_load_snapshot(
    snapshot::SnapshotLoadRequest request) {
    if (state_->totals.stopped || state_->shutdown_started) {
        return snapshot::SnapshotLoadSubmit::stopped;
    }
    return state_->service->try_load_candidate(std::move(request));
}

std::optional<snapshot::SnapshotLoadCompletion> OnlineServer::take_loaded_snapshot() {
    return state_->service->take_loaded_candidate();
}

snapshot::SnapshotHandle OnlineServer::current_snapshot() const noexcept {
    return state_->service->current_snapshot();
}

base::SysResult<snapshot::SnapshotPublishResult> OnlineServer::publish_snapshot(
    snapshot::SnapshotHandle candidate) noexcept {
    if (state_->totals.stopped || state_->shutdown_started) {
        return base::errno_code(ECANCELED);
    }
    return state_->service->publish_candidate(std::move(candidate));
}

std::error_code OnlineServer::shutdown(std::int64_t timeout_ms) {
    if (state_->totals.stopped) {
        return state_->totals.first_error;
    }
    if (timeout_ms < 0 || timeout_ms > 86400000) {
        return base::errno_code(EINVAL);
    }
    if (const auto value = state_->publication_error.load()) {
        state_->record(base::errno_code(value));
    }
    if (state_->totals.first_error) {
        return state_->stop();
    }
    const auto current = io::monotonic_now();
    const auto duration = timeout_ms * 1000000;
    if (current > std::numeric_limits<io::DeadlineTime>::max() - duration) {
        state_->record(base::errno_code(EOVERFLOW));
        return state_->stop();
    }
    const auto end = current + duration;
    const auto deadline = end ? end : 1; // timerfd 的 0 表示 disarm，不能作为截止点
    // 唯一 Reactor 线程同步推进排空，等待 worker 自己处理已被取消的任务不可行
    state_->begin_shutdown();
    state_->pool->request_stop();
    state_->drain_deadline.store(deadline);
    state_->close_listener();
    if (state_->totals.reactor.cleanup_error) {
        state_->record(state_->totals.reactor.cleanup_error);
        return state_->stop();
    }
    try {
        while (!state_->core->drained()) {
            state_->step(100);
        }
    } catch (...) {
        state_->record(exception_code());
    }
    // 网络排空结束不等于 worker 全部返回；stop 内仍完整 join 后才释放 fd
    return state_->stop();
}

OnlineServerReport OnlineServer::report() const {
    auto result = state_->totals;
    if (state_->pool) {
        result.workers = state_->pool->report();
    }
    if (state_->core) {
        state_->core->observe_metrics();
        result.reactor = state_->totals.reactor;
    }
    if (!result.first_error && state_->publication_error.load()) {
        result.first_error = base::errno_code(state_->publication_error.load());
    }
    return result;
}

observability::Snapshot OnlineServer::metrics() const {
    observability::Snapshot out;
    out.connections.accepted = static_cast<std::uint64_t>(state_->totals.accepted);
    out.connections.rejected = static_cast<std::uint64_t>(state_->totals.rejected);
    if (state_->core) {
        state_->core->observe_metrics();
    }
    fill_reactor_metrics(out, state_->totals.reactor);
    out.queues.completions = state_->completions
                                 ? static_cast<std::uint64_t>(
                                       state_->completions->status().size)
                                 : 0;
    if (state_->pool) {
        const auto workers = state_->pool->report();
        const auto queue = state_->pool->queue_status();
        out.queues.tasks = static_cast<std::uint64_t>(queue.size);
        out.queues.task_capacity = static_cast<std::uint64_t>(queue.capacity);
        out.workers.count = static_cast<std::uint64_t>(state_->worker_count);
        out.workers.busy = workers.busy;
        out.workers.succeeded = workers.succeeded;
        out.workers.failed = workers.failed;
    }
    out.queries = state_->queries.snapshot();
    if (state_->service) {
        const auto cache = state_->service->cache_stats();
        out.cache = {cache.hits, cache.misses, cache.evictions, cache.entries, cache.bytes};
        const auto snapshot = state_->service->current_snapshot();
        const auto *manifest = snapshot->manifest();
        if (manifest != nullptr) {
            out.index.version = manifest->snapshot.value();
            out.index.documents = manifest->search.documents;
            out.index.terms = manifest->search.terms;
            out.index.recommendation_terms = manifest->recommendation.terms;
        }
    }
    out.shutdown.started = state_->shutdown_started;
    out.shutdown.finished = state_->totals.stopped;
    out.shutdown.elapsed_us = state_->shutdown_us;
    return out;
}

} // namespace finch::server
