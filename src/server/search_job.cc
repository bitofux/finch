/*
 * PROJECT : FINCH
 * FILE    : search_job.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : Worker查询任务与请求提交者实现 
 */

#include <finch/server/search_job.hpp>

#include <cerrno>
#include <chrono>
#include <new>
#include <optional>
#include <system_error>
#include <utility>
#include <variant>

namespace finch::server {
namespace {

// 把 worker 抛出的异常映射为 errno 风格的本地错误
int exception_code() noexcept {
    try {
        throw;
    } catch (const std::system_error &error) {
        return error.code().value();
    } catch (const std::bad_alloc &) {
        return ENOMEM;
    } catch (...) {
        return EIO;
    }
}

// 只记录首个非零发布错误
void first(std::atomic<int> &error, int value) noexcept {
    int empty = 0;
    (void)error.compare_exchange_strong(empty, value);
}

// 把服务观察值映射为日志缓存状态
observability::CacheState log_cache_state(service::CacheObservation observation) noexcept {
    using State = observability::CacheState;
    switch (observation) {
        case service::CacheObservation::not_checked:
            return State::not_checked;
        case service::CacheObservation::disabled:
            return State::disabled;
        case service::CacheObservation::miss:
            return State::miss;
        case service::CacheObservation::hit:
            return State::hit;
        case service::CacheObservation::unavailable:
            return State::unavailable;
    }
    return State::not_checked;
}

// 记录一次查询完成日志；logger 为空时不写
void log_query(observability::Logger *logger,
    const base::ConnectionId &route,
    std::uint64_t request_id,
    const service::SearchServiceResult &result,
    std::uint64_t elapsed_us,
    service::CacheObservation observation,
    std::optional<std::uint64_t> index_version,
    bool observe_cache) {
    if (logger == nullptr) {
        return;
    }
    observability::Record record;
    record.level = observability::Level::debug;
    record.module = observability::Module::worker;
    record.event = observability::Event::query_finished;
    record.code = observability::Code::ok;
    record.reactor_id = route.reactor_id;
    record.connection_id = route.slot_index;
    record.generation = route.generation;
    record.request_id = request_id;
    record.index_version = index_version;
    record.elapsed_us = elapsed_us;
    record.cache_state = observability::CacheState::not_checked;
    if (observe_cache) {
        // 只写本次调用的局部观察值，不用共享 LRU 计数差猜命中
        record.cache_state = log_cache_state(observation);
        record.module = observability::Module::cache;
        record.event = observability::Event::cache_lookup;
        logger->write(record);
        record.module = observability::Module::worker;
        record.event = observability::Event::query_finished;
        if (const auto *body = std::get_if<std::string>(&result)) {
            logger->write_query(record, *body);
        }
    }
    if (const auto *status = std::get_if<protocol::ErrorStatus>(&result)) {
        record.level = observability::Level::warn;
        record.module = observability::Module::worker;
        record.event = observability::Event::query_finished;
        record.code = observability::Code::business_error;
        record.native_error = static_cast<int>(*status);
        logger->write(record);
    }
}

// 记录一次结果发布日志；通知失败也视为发布失败
void log_publication(observability::Logger *logger,
    const base::ConnectionId &route,
    std::uint64_t request_id,
    const CompletionWakeupResult &receipt) {
    if (logger == nullptr) {
        return;
    }
    const bool published = receipt.publish == service::CompletionPublishResult::accepted
                           && !receipt.notification_error;
    observability::Record record;
    record.level = published ? observability::Level::debug : observability::Level::warn;
    record.module = observability::Module::worker;
    record.event = published ? observability::Event::completion_published
                             : observability::Event::completion_rejected;
    record.code = published ? observability::Code::ok : observability::Code::publication_failed;
    record.reactor_id = route.reactor_id;
    record.connection_id = route.slot_index;
    record.generation = route.generation;
    record.request_id = request_id;
    record.native_error = receipt.notification_error.value();
    logger->write(record);
}

} // namespace

SearchJob::SearchJob(const service::SearchService &service,
    CompletionTarget target,
    std::atomic<int> &error,
    observability::Logger *logger,
    observability::QueryCounters &metrics,
    std::unique_ptr<service::RoutedSearchTask> task)
    : service_(service), target_(target), error_(error), logger_(logger), metrics_(metrics),
      task_(std::move(task)) {}

void SearchJob::execute() {
    try {
        run();
    } catch (...) {
        first(error_, exception_code());
    }
}

std::unique_ptr<service::RoutedSearchTask> SearchJob::take_task() noexcept {
    return std::move(task_);
}

void SearchJob::run() {
    if (!task_ || !task_->valid() || target_.queue == nullptr) {
        first(error_, EINVAL);
        return;
    }
    const auto *request = task_->payload()->request();
    if (request == nullptr) {
        first(error_, EINVAL);
        return;
    }
    const auto route = task_->route();
    const auto request_id = request->request_id;

    // 服务异常映射为固定内部错误，不递归构造第二个错误
    const auto observe_cache =
        logger_ != nullptr && logger_->enabled(observability::Level::debug);
    service::CacheObservation observation = service::CacheObservation::not_checked;
    std::optional<std::uint64_t> index_version;
    const auto begin = std::chrono::steady_clock::now();
    service::SearchServiceResult result = protocol::ErrorStatus::internal_error;
    try {
        result = service_.execute(*task_->payload(),
            observe_cache ? &observation : nullptr,
            logger_ != nullptr ? &index_version : nullptr);
    } catch (...) {
        result = protocol::ErrorStatus::internal_error;
    }
    const auto elapsed_us =
        static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - begin)
                .count());
    const bool search = request->message_type == protocol::MessageType::search_request;
    metrics_.record(search ? observability::QueryKind::search : observability::QueryKind::suggest,
        elapsed_us,
        std::holds_alternative<std::string>(result));
    log_query(logger_,
        route,
        request_id,
        result,
        elapsed_us,
        observation,
        index_version,
        observe_cache);

    auto built =
        std::holds_alternative<std::string>(result)
            ? service::RoutedCompletion::success(*task_, std::get<std::string>(result))
            : service::RoutedCompletion::error(*task_, std::get<protocol::ErrorStatus>(result));
    if (!std::holds_alternative<service::RoutedCompletion>(built)) {
        first(error_, EMSGSIZE);
        return;
    }
    auto completion = std::make_unique<service::RoutedCompletion>(
        std::get<service::RoutedCompletion>(std::move(built)));
    const auto receipt = try_publish_and_notify(*target_.queue, completion, target_.wakeup_fd);
    log_publication(logger_, route, request_id, receipt);
    // stopping 期间 closed 是预期立即丢弃；其他拒绝或通知失败停整体，不重投
    if (receipt.publish != service::CompletionPublishResult::accepted
        && receipt.publish != service::CompletionPublishResult::closed) {
        first(error_, ENOBUFS);
    }
    if (receipt.notification_error) {
        first(error_, receipt.notification_error.value());
    }
}

Submitter::Submitter(const service::SearchService &service,
    std::atomic<int> &error,
    observability::Logger *logger,
    observability::QueryCounters &metrics)
    : service_(service), error_(error), logger_(logger), metrics_(metrics) {}

void Submitter::bind(CompletionTarget target, concurrency::WorkerPool *pool) noexcept {
    target_ = target;
    pool_ = pool;
}

concurrency::TaskSubmitResult Submitter::try_submit(
    std::unique_ptr<service::RoutedSearchTask> &source) {
    if (!source || !source->valid() || pool_ == nullptr) {
        return concurrency::TaskSubmitResult::invalid_task;
    }
    auto job = std::make_unique<SearchJob>(
        service_, target_, error_, logger_, metrics_, std::move(source));
    std::unique_ptr<concurrency::WorkerTask> erased = std::move(job);
    try {
        const auto receipt = pool_->try_submit(erased);
        if (receipt != concurrency::TaskSubmitResult::accepted && erased) {
            source = static_cast<SearchJob *>(erased.get())->take_task();
        }
        return receipt;
    } catch (...) {
        if (erased) {
            source = static_cast<SearchJob *>(erased.get())->take_task();
        }
        throw;
    }
}

} // namespace finch::server
