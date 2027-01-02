#include "coordinator/task_manager.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using transcoder::Task;
using transcoder::TaskManager;

TEST(TaskManager, HandsOutTasksRoundRobinOrderedByQuality) {
    TaskManager manager({"c0", "c1", "c2"}, {720, 360}, 2);

    // Worker 0 owns tasks 0, 2 and 4. Worker 1 owns tasks 1, 3 and 5.
    const auto first = manager.request_task(0);
    ASSERT_TRUE(first);
    EXPECT_EQ(first->id, 0);
    EXPECT_EQ(first->segment, "c0");
    EXPECT_EQ(first->quality, 720);

    const auto other = manager.request_task(1);
    ASSERT_TRUE(other);
    EXPECT_EQ(other->id, 1);

    EXPECT_EQ(manager.request_task(0)->id, 2);

    const auto last = manager.request_task(0);
    ASSERT_TRUE(last);
    EXPECT_EQ(last->id, 4);
    EXPECT_EQ(last->segment, "c1");
    EXPECT_EQ(last->quality, 360);

    EXPECT_FALSE(manager.request_task(0));  // tasks 3 and 5 belong to worker 1
}

TEST(TaskManager, FinishesWhenEveryTaskSucceeds) {
    TaskManager manager({"c0", "c1"}, {720}, 1);
    while (const auto task = manager.request_task(0)) {
        manager.report_success(0, task->id);
    }
    EXPECT_EQ(manager.wait_until_finished(), std::nullopt);
}

TEST(TaskManager, WaitsUntilLastTaskIsReported) {
    TaskManager manager({"c0"}, {720}, 1);
    const auto task = manager.request_task(0);
    auto result = std::async(std::launch::async, [&] { return manager.wait_until_finished(); });

    EXPECT_EQ(result.wait_for(std::chrono::milliseconds(50)), std::future_status::timeout);
    manager.report_success(0, task->id);
    EXPECT_EQ(result.get(), std::nullopt);
}

TEST(TaskManager, FailureStopsNewTasksButWaitsForRunningOnes) {
    TaskManager manager({"c0", "c1", "c2", "c3"}, {720}, 2);
    const auto failing = manager.request_task(0);
    const auto running = manager.request_task(1);

    manager.report_failure(0, failing->id, "broken segment");
    EXPECT_FALSE(manager.request_task(0));
    EXPECT_FALSE(manager.request_task(1));

    auto result = std::async(std::launch::async, [&] { return manager.wait_until_finished(); });
    EXPECT_EQ(result.wait_for(std::chrono::milliseconds(50)), std::future_status::timeout);
    manager.report_failure(1, running->id, "second error");
    EXPECT_EQ(result.get(), "broken segment");  // the first error is kept
}

TEST(TaskManager, RejectsInvalidReports) {
    TaskManager manager({"c0", "c1"}, {720}, 2);
    EXPECT_THROW(manager.report_success(0, 0), std::invalid_argument);  // not handed out

    manager.request_task(0);
    EXPECT_THROW(manager.report_success(1, 0), std::invalid_argument);  // wrong worker
    EXPECT_THROW(manager.report_success(0, 99), std::invalid_argument);
    EXPECT_THROW(manager.report_success(0, -1), std::invalid_argument);

    manager.report_success(0, 0);
    EXPECT_THROW(manager.report_success(0, 0), std::invalid_argument);  // reported twice
}

TEST(TaskManager, RejectsInvalidWorkers) {
    EXPECT_THROW(TaskManager({"c0"}, {720}, 0), std::invalid_argument);
    TaskManager manager({"c0"}, {720}, 2);
    EXPECT_THROW(manager.request_task(-1), std::invalid_argument);
    EXPECT_THROW(manager.request_task(2), std::invalid_argument);
}

// Many threads at once. Several share a worker number so that they compete for the
// same tasks, which is where a missing lock would hand out a task twice.
TEST(TaskManager, HandsOutEachTaskOnceUnderContention) {
    constexpr int kWorkers = 2;
    constexpr int kThreads = 8;
    const std::vector<std::string> segments(5000, "segment");
    TaskManager manager(segments, {720, 360}, kWorkers);

    std::vector<std::atomic<int>> times_handed_out(segments.size() * 2);
    std::atomic<int> rejected_reports = 0;
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
        threads.emplace_back([&, worker = i % kWorkers] {
            while (const auto task = manager.request_task(worker)) {
                ++times_handed_out[task->id];
                try {
                    manager.report_success(worker, task->id);
                } catch (const std::invalid_argument&) {
                    ++rejected_reports;
                }
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }

    // Checked first: if these are wrong, the wait below might never end.
    ASSERT_EQ(rejected_reports, 0);
    for (const auto& count : times_handed_out) {
        ASSERT_EQ(count, 1);
    }
    EXPECT_EQ(manager.wait_until_finished(), std::nullopt);
}

}  // namespace
