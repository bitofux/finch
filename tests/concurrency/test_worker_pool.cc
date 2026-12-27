/*
 * PROJECT : FINCH
 * FILE    : test_worker_pool.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 
 */

#include "../support/check.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#include <finch/concurrency/worker_pool.hpp>

using namespace finch::concurrency;

namespace {

// 同步闸门：让worker停在execute内，控制者检查队列状态后再放行
struct Gate {
    std::mutex mutex;
    std::condition_variable cv;
    bool entered = false;
    bool released = false;

    void hold() {
        std::unique_lock<std::mutex> lock(mutex);
        entered = true;
        cv.notify_all();
        cv.wait(lock, [this] {
            return released;
        });
    }

    void wait_entered() {
        std::unique_lock<std::mutex> lock(mutex);
        CHECK(cv.wait_for(lock, std::chrono::seconds(5), [this] {
            return entered;
        }));
    }

    void release() {
        {
            const std::lock_guard<std::mutex> lock(mutex);
            released = true;
        }
        cv.notify_all();
    }
};

struct Job final : WorkerTask {
    std::function<void()> body;    // execute的动作
    std::function<void()> cleanup; // 析构时执行，用于观察销毁线程

    Job(std::function<void()> action, std::function<void()> destroy = {})
        : body(std::move(action)), cleanup(std::move(destroy)) {}

    void execute() override {
        body();
    }

    ~Job() noexcept override {
        if (cleanup) {
            cleanup();
        }
    }
};

std::unique_ptr<WorkerTask> job(std::function<void()> body, std::function<void()> cleanup = {}) {
    return std::make_unique<Job>(std::move(body), std::move(cleanup));
}

// 提交并返回结果；任务先落到具名变量，满足try_submit的左值要求
TaskSubmitResult submit(WorkerPool &pool, std::unique_ptr<WorkerTask> task) {
    return pool.try_submit(task);
}

} // namespace

int main() {
    // 1. 非法线程数与容量抛异常
    {
        bool threw = false;
        try {
            WorkerPool pool(0, 1);
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        CHECK(threw);
        threw = false;
        try {
            WorkerPool pool(65, 1);
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        CHECK(threw);
        threw = false;
        try {
            WorkerPool pool(1, 0);
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        CHECK(threw);
    }

    // 2. 单worker按FIFO执行；异常被隔离且继续消费；任务在worker上销毁
    {
        WorkerPool pool(1, 8);
        Gate gate;
        CHECK(submit(pool, job([&] {
            gate.hold();
        })) == TaskSubmitResult::accepted);
        gate.wait_entered();

        std::vector<int> order;
        std::thread::id executor;
        std::thread::id destroyer;
        CHECK(submit(pool, job([&] {
            order.push_back(1);
            throw 17;
        })) == TaskSubmitResult::accepted);
        CHECK(submit(pool, job([&] {
            order.push_back(2);
        })) == TaskSubmitResult::accepted);
        CHECK(submit(pool,
                  job(
                      [&] {
                          order.push_back(3);
                          executor = std::this_thread::get_id();
                      },
                      [&] {
                          destroyer = std::this_thread::get_id();
                          (void)pool.queue_status();
                          (void)pool.report(); // 在任务析构中访问池，证明不持池锁销毁
                      }))
              == TaskSubmitResult::accepted);

        CHECK(pool.report().busy == 1); // 只有占住闸门的blocker在执行
        gate.release();
        pool.join();

        CHECK(order == (std::vector<int>{1, 2, 3}));
        CHECK(executor == destroyer && executor != std::this_thread::get_id());
        const auto report = pool.report();
        CHECK(report.succeeded == 3 && report.failed == 1 && report.busy == 0);
    }

    // 3. 满、关闭拒绝并保留源；关闭后继续排空
    {
        WorkerPool pool(1, 1);
        Gate gate;
        CHECK(submit(pool, job([&] {
            gate.hold();
        })) == TaskSubmitResult::accepted);
        gate.wait_entered();
        auto queued = job([] {
        });
        auto *identity = queued.get();
        CHECK(pool.try_submit(queued) == TaskSubmitResult::accepted);
        auto rejected = job([] {
        });
        auto *rejected_id = rejected.get();
        CHECK(pool.try_submit(rejected) == TaskSubmitResult::full && rejected.get() == rejected_id);
        std::unique_ptr<WorkerTask> empty;
        CHECK(pool.try_submit(empty) == TaskSubmitResult::invalid_task);

        pool.request_stop();
        pool.request_stop(); // 幂等
        CHECK(
            pool.try_submit(rejected) == TaskSubmitResult::closed && rejected.get() == rejected_id);
        gate.release();
        pool.join();
        pool.join(); // 重复join安全
        const auto status = pool.queue_status();
        CHECK(status.closed && status.size == 0);
    }

    // 4. worker不能join自己的池
    {
        WorkerPool pool(1, 1);
        Gate gate;
        bool rejected = false;
        bool remained_open = false;
        CHECK(submit(pool, job([&] {
            gate.hold();
            try {
                pool.join();
            } catch (const std::logic_error &) {
                rejected = true;
            }
            remained_open = !pool.queue_status().closed; // 拒绝不隐式关闭入口
        })) == TaskSubmitResult::accepted);
        gate.wait_entered();
        gate.release();
        // 用第二任务同步，确认第一任务已完成检查后再由控制者join，避免与close竞态
        std::atomic<bool> finished{false};
        CHECK(submit(pool, job([&] {
            finished = true;
        })) == TaskSubmitResult::accepted);
        while (!finished.load()) {
            std::this_thread::yield();
        }
        pool.join();
        CHECK(rejected && remained_open);
    }

    std::cout << "ok\n";
    return 0;
}
