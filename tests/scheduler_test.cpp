#include "scheduler/scheduler.h"
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
namespace {
SchedulerConfig test_config() { SchedulerConfig c; c.wheel.tick_ms = 2; c.wheel.wheel_sizes = {8, 8, 8}; c.callback_threads = 2; return c; }
}
TEST(SchedulerTest, DelayedTaskRuns) {
    auto config = test_config(); Scheduler scheduler(config); std::atomic<int> count{0};
    scheduler.start(); scheduler.add_delay_task(20, [&] { ++count; }); std::this_thread::sleep_for(80ms); scheduler.stop();
    EXPECT_EQ(count.load(), 1); EXPECT_EQ(scheduler.metrics().executed_tasks, 1u);
}
TEST(SchedulerTest, CancelPendingTask) {
    auto config = test_config(); Scheduler scheduler(config); std::atomic<int> count{0}; scheduler.start();
    auto id = scheduler.add_delay_task(100, [&] { ++count; }); EXPECT_TRUE(scheduler.cancel_task(id));
    std::this_thread::sleep_for(120ms); scheduler.stop(); EXPECT_EQ(count.load(), 0);
}
TEST(SchedulerTest, ConcurrentAddAndCancel) {
    auto config = test_config(); config.max_tasks = 10000; Scheduler scheduler(config); scheduler.start();
    std::mutex mutex; std::vector<uint64_t> ids; std::vector<std::thread> producers;
    for (int t = 0; t < 8; ++t) producers.emplace_back([&] { std::vector<uint64_t> local;
        for (int i = 0; i < 200; ++i) local.push_back(scheduler.add_delay_task(5000, [] {}));
        std::lock_guard<std::mutex> lock(mutex); ids.insert(ids.end(), local.begin(), local.end()); });
    for (auto& t : producers) t.join(); std::vector<std::thread> cancellers;
    for (int t = 0; t < 8; ++t) cancellers.emplace_back([&, t] { for (size_t i = static_cast<size_t>(t); i < ids.size(); i += 8) scheduler.cancel_task(ids[i]); });
    for (auto& t : cancellers) t.join(); scheduler.stop(StopMode::immediate);
}
TEST(SchedulerTest, RepeatingTaskCanBeCancelled) {
    auto config = test_config(); Scheduler scheduler(config); std::atomic<int> count{0}; scheduler.start();
    auto id = scheduler.add_loop_task(10, [&] { ++count; }); std::this_thread::sleep_for(60ms); EXPECT_TRUE(scheduler.cancel_task(id));
    int before = count.load(); std::this_thread::sleep_for(40ms); scheduler.stop(); EXPECT_EQ(count.load(), before);
}
TEST(SchedulerTest, CallbackExceptionDoesNotStopScheduler) {
    auto config = test_config(); Scheduler scheduler(config); std::atomic<int> count{0}; scheduler.start();
    scheduler.add_delay_task(10, [] { throw std::runtime_error("expected"); });
    scheduler.add_delay_task(20, [&] { ++count; }); std::this_thread::sleep_for(60ms); scheduler.stop(); EXPECT_EQ(count.load(), 1);
}
TEST(SchedulerTest, InvalidCallbackAndDelayRejected) {
    Scheduler scheduler; EXPECT_THROW(scheduler.add_delay_task(1, {}), std::invalid_argument);
    EXPECT_THROW(scheduler.add_delay_task(0, [] {}), std::invalid_argument);
    EXPECT_THROW(scheduler.add_loop_task(0, [] {}), std::invalid_argument);
}
TEST(SchedulerTest, StartAndStopAreIdempotent) {
    auto config = test_config(); Scheduler scheduler(config); scheduler.start(); scheduler.start();
    scheduler.stop(StopMode::graceful); scheduler.stop(StopMode::graceful); EXPECT_NO_THROW(scheduler.start()); scheduler.stop(StopMode::immediate);
}
TEST(SchedulerTest, TaskLimitIsEnforced) {
    auto config = test_config(); config.max_tasks = 2; Scheduler scheduler(config);
    scheduler.add_delay_task(10000, [] {}); scheduler.add_delay_task(10000, [] {});
    EXPECT_THROW(scheduler.add_delay_task(10000, [] {}), std::runtime_error); scheduler.stop(StopMode::immediate);
}
TEST(SchedulerTest, DropNewQueuePolicyCountsDroppedTasks) {
    auto config = test_config(); config.callback_threads = 1; config.max_queue_size = 1;
    config.queue_full_policy = QueueFullPolicy::DROP_NEW; Scheduler scheduler(config);
    std::atomic<bool> entered{false}, release{false}; scheduler.start();
    scheduler.add_delay_task(5, [&] { entered.store(true); while (!release.load()) std::this_thread::yield(); });
    while (!entered.load()) std::this_thread::yield();
    for (int i = 0; i < 30; ++i) scheduler.add_delay_task(5, [] {});
    std::this_thread::sleep_for(30ms); auto m = scheduler.metrics();
    EXPECT_GT(m.queue_full_count, 0u); EXPECT_GT(m.dropped_tasks, 0u); release.store(true); scheduler.stop(StopMode::immediate);
}
TEST(SchedulerTest, DropOldQueuePolicyCountsDroppedTasks) {
    auto config = test_config(); config.callback_threads = 1; config.max_queue_size = 1;
    config.queue_full_policy = QueueFullPolicy::DROP_OLD; Scheduler scheduler(config);
    std::atomic<bool> entered{false}, release{false}; scheduler.start();
    scheduler.add_delay_task(5, [&] { entered.store(true); while (!release.load()) std::this_thread::yield(); });
    while (!entered.load()) std::this_thread::yield();
    for (int i = 0; i < 20; ++i) scheduler.add_delay_task(5, [] {});
    std::this_thread::sleep_for(30ms); EXPECT_GT(scheduler.metrics().dropped_tasks, 0u);
    release.store(true); scheduler.stop(StopMode::immediate);
}
TEST(SchedulerTest, BlockQueuePolicyAppliesBackpressure) {
    auto config = test_config(); config.callback_threads = 1; config.max_queue_size = 1;
    config.queue_full_policy = QueueFullPolicy::BLOCK; Scheduler scheduler(config);
    std::atomic<bool> entered{false}, release{false}; scheduler.start();
    scheduler.add_delay_task(5, [&] { entered.store(true); while (!release.load()) std::this_thread::yield(); });
    while (!entered.load()) std::this_thread::yield();
    for (int i = 0; i < 20; ++i) scheduler.add_delay_task(5, [] {});
    std::this_thread::sleep_for(30ms); EXPECT_GT(scheduler.metrics().blocked_enqueue_count, 0u);
    release.store(true); scheduler.stop(StopMode::graceful);
}
TEST(SchedulerTest, ConcurrentSubmitDuringStopIsRejectedAfterStop) {
    auto config = test_config(); Scheduler scheduler(config); scheduler.start(); std::atomic<bool> go{true};
    std::thread producer([&] { while (go.load()) { try { scheduler.add_delay_task(10000, [] {}); } catch (const std::runtime_error&) { break; } } });
    std::this_thread::sleep_for(10ms); scheduler.stop(StopMode::immediate); go.store(false); producer.join();
    EXPECT_THROW(scheduler.add_delay_task(10, [] {}), std::runtime_error);
}
TEST(SchedulerTest, DriftPercentilesAreAvailable) {
    auto config = test_config(); config.collect_drift_samples = true; Scheduler scheduler(config); std::atomic<int> count{0}; scheduler.start();
    for (int i = 0; i < 30; ++i) scheduler.add_delay_task(5 + static_cast<uint64_t>(i), [&] { ++count; });
    std::this_thread::sleep_for(150ms); scheduler.stop(); auto m = scheduler.metrics();
    EXPECT_EQ(count.load(), 30); EXPECT_GE(m.scheduling_drift_p99_ms, m.scheduling_drift_p50_ms);
}
TEST(SchedulerTest, HierarchicalCascadeAndLongDelay) {
    auto config = test_config(); config.wheel.wheel_sizes = {4, 4, 4}; Scheduler scheduler(config);
    std::atomic<int> count{0}; scheduler.start(); scheduler.add_delay_task(120, [&] { ++count; });
    std::this_thread::sleep_for(220ms); scheduler.stop(); EXPECT_EQ(count.load(), 1);
}
TEST(SchedulerTest, ImmediateStopDropsQueuedCallbacks) {
    auto config = test_config(); config.callback_threads = 1; Scheduler scheduler(config);
    std::atomic<bool> entered{false}, release{false}; std::atomic<int> later{0}; scheduler.start();
    scheduler.add_delay_task(5, [&] { entered.store(true); while (!release.load()) std::this_thread::yield(); });
    while (!entered.load()) std::this_thread::yield();
    scheduler.add_delay_task(5, [&] { ++later; }); std::this_thread::sleep_for(20ms);
    std::thread releaser([&] { std::this_thread::sleep_for(20ms); release.store(true); });
    scheduler.stop(StopMode::immediate); releaser.join(); EXPECT_EQ(later.load(), 0);
}
