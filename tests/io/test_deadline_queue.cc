/*
 * PROJECT : FINCH
 * FILE    : test_deadline_queue.cc
 * AUTHOR  : bitofux
 * DATE    : 2026-12-27
 * BRIEF   : 期限队列测试
 */

#include "../support/check.hpp"

#include <stdexcept>

#include <finch/io/deadline_queue.hpp>

using finch::io::DeadlineQueue;
using finch::io::DeadlineUpdate;

int main() {
    // 1. 非法容量
    {
        bool threw = false;
        try {
            DeadlineQueue invalid{0};
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        CHECK(threw);
    }

    // 2. 插入、替换、删除与排序
    {
        DeadlineQueue queue(3);
        CHECK(queue.capacity() == 3 && queue.size() == 0);
        CHECK(!queue.next());

        CHECK(queue.upsert({0, 10}) == DeadlineUpdate::invalid);
        CHECK(queue.upsert({1, 0}) == DeadlineUpdate::invalid);
        CHECK(queue.upsert({1, -5}) == DeadlineUpdate::invalid);

        CHECK(queue.upsert({1, 30}) == DeadlineUpdate::stored);
        CHECK(queue.upsert({2, 10}) == DeadlineUpdate::stored);
        CHECK(queue.upsert({3, 10}) == DeadlineUpdate::stored);
        CHECK(queue.size() == 3);
        CHECK(queue.upsert({4, 20}) == DeadlineUpdate::full);

        const auto first = queue.next();
        CHECK(first && first->key == 2 && first->when == 10);

        // 同 key 原位替换，不占新条目
        CHECK(queue.upsert({1, 5}) == DeadlineUpdate::stored);
        CHECK(queue.size() == 3);
        const auto updated = queue.next();
        CHECK(updated && updated->key == 1 && updated->when == 5);

        CHECK(queue.erase(2));
        CHECK(!queue.erase(2));
        CHECK(queue.size() == 2);
        const auto remaining = queue.next();
        CHECK(remaining && remaining->key == 1 && remaining->when == 5);
    }

    // 3. 到期边界：等于当前时间也到期
    {
        DeadlineQueue queue(3);
        CHECK(queue.upsert({1, 10}) == DeadlineUpdate::stored);
        CHECK(queue.upsert({2, 20}) == DeadlineUpdate::stored);
        CHECK(!queue.pop_due(9));
        const auto due = queue.pop_due(10);
        CHECK(due && due->key == 1 && due->when == 10);
        CHECK(queue.size() == 1);
        CHECK(!queue.pop_due(19));
        const auto second = queue.pop_due(20);
        CHECK(second && second->key == 2 && second->when == 20);
        CHECK(queue.size() == 0);
    }

    std::cout << "ok\n";
    return 0;
}
