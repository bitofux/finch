/*
 * PROJECT : FINCH
 * FILE    : test_task_queue.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-26
 * BRIEF   : 任务队列测试 
 */

#include "../support/check.hpp"

#include <atomic>
#include <memory>
#include <stdexcept>
#include <thread>

#include <finch/concurrency/task_queue.hpp>

using finch::concurrency::TaskQueue;
using finch::concurrency::TaskSubmitResult;

namespace {

struct Item {
    int value;
};

std::unique_ptr<Item> make(int value) {
    return std::make_unique<Item>(Item{value});
}

} // namespace

int main() {
    // 1. 容量为0抛异常
    {
        bool threw = false;
        try {
            TaskQueue<Item> queue(0);
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        CHECK(threw);
    }

    // 2. FIFO提交、取出与状态
    {
        TaskQueue<Item> queue(3);
        auto first = make(1);
        auto second = make(2);
        CHECK(queue.try_submit(first) == TaskSubmitResult::accepted);
        CHECK(!first); // accepted后源被移走
        CHECK(queue.try_submit(second) == TaskSubmitResult::accepted);
        const auto status = queue.status();
        CHECK(status.capacity == 3 && status.size == 2 && !status.closed);
        CHECK(queue.try_pop()->value == 1);
        CHECK(queue.try_pop()->value == 2);
        CHECK(!queue.try_pop());
    }

    // 3. 满时拒绝并保留源；取出后可重试
    {
        TaskQueue<Item> queue(2);
        auto one = make(1);
        auto two = make(2);
        auto three = make(3);
        CHECK(queue.try_submit(one) == TaskSubmitResult::accepted);
        CHECK(queue.try_submit(two) == TaskSubmitResult::accepted);
        CHECK(queue.try_submit(three) == TaskSubmitResult::full);
        CHECK(three && three->value == 3);
        CHECK(queue.try_pop()->value == 1);
        CHECK(queue.try_submit(three) == TaskSubmitResult::accepted);
    }

    // 4. 空源与关闭拒绝；关闭后按FIFO排空
    {
        TaskQueue<Item> queue(2);
        std::unique_ptr<Item> empty;
        CHECK(queue.try_submit(empty) == TaskSubmitResult::invalid_task);
        auto item = make(7);
        CHECK(queue.try_submit(item) == TaskSubmitResult::accepted);
        queue.close();
        queue.close(); // 幂等
        auto late = make(8);
        CHECK(queue.try_submit(late) == TaskSubmitResult::closed);
        CHECK(late && late->value == 8);
        const auto status = queue.status();
        CHECK(status.closed && status.size == 1);
        CHECK(queue.wait_pop()->value == 7);
        CHECK(!queue.wait_pop());
    }

    // 5. 消费者线程被提交与关闭唤醒
    {
        TaskQueue<Item> queue(2);
        std::atomic<int> sum{0};
        std::thread consumer([&] {
            while (auto task = queue.wait_pop()) {
                sum += task->value;
            }
        });
        auto item = make(4);
        CHECK(queue.try_submit(item) == TaskSubmitResult::accepted);
        queue.close();
        consumer.join();
        CHECK(sum.load() == 4);
    }

    std::cout << "ok\n";
    return 0;
}
