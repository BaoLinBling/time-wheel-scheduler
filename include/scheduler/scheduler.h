#ifndef SCHEDULER_H
#define SCHEDULER_H
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>
#include "time_wheel/time_wheel.h"
#include "task/task.h"

enum class QueueFullPolicy { BLOCK, DROP_NEW, DROP_OLD };
enum class StopMode { graceful, immediate };
struct SchedulerConfig {
    TimeWheelConfig wheel;
    size_t callback_threads = 2;
    size_t max_callback_threads = 64;
    size_t max_queue_size = 4096;
    QueueFullPolicy queue_full_policy = QueueFullPolicy::DROP_NEW;
    size_t max_tasks = 1000000;
    bool collect_drift_samples = false;
};
struct SchedulerMetrics {
    uint64_t pending_tasks = 0, executed_tasks = 0, cancelled_tasks = 0;
    uint64_t scheduling_drift_total_ms = 0, scheduling_drift_avg_ms = 0, scheduling_drift_max_ms = 0;
    uint64_t scheduling_drift_p50_ms = 0, scheduling_drift_p90_ms = 0, scheduling_drift_p95_ms = 0, scheduling_drift_p99_ms = 0;
    uint64_t callback_avg_duration_us = 0, callback_max_duration_us = 0;
    uint64_t queue_length = 0, queue_full_count = 0, dropped_tasks = 0, blocked_enqueue_count = 0;
};
class Scheduler {
public:
    Scheduler(); explicit Scheduler(const SchedulerConfig& config); ~Scheduler();
    Scheduler(const Scheduler&) = delete; Scheduler& operator=(const Scheduler&) = delete;
    void start(); void stop(); void stop(StopMode mode);
    uint64_t add_delay_task(uint64_t delay_ms, TaskCallback cb);
    uint64_t add_loop_task(uint64_t interval_ms, TaskCallback cb);
    bool cancel_task(uint64_t task_id);
    SchedulerMetrics metrics() const; TaskStatus task_status(uint64_t task_id) const;
private:
    static uint64_t next_task_id(); void run_loop(); void worker_loop();
    void enqueue_expired(std::list<TaskPtr>& tasks); void execute_task(const TaskPtr& task);
    uint64_t add_task(uint64_t delay_ms, uint64_t interval_ms, TaskCallback cb);
    void record_drift(uint64_t drift); uint64_t drift_percentile(double q) const;
    SchedulerConfig config_; TimeWheel wheel_; std::thread thread_; std::vector<std::thread> workers_;
    std::atomic<bool> running_{false}, stopping_{false}, drain_workers_{true};
    mutable std::mutex lifecycle_mutex_, stop_mutex_, wheel_mutex_, tasks_mutex_, queue_mutex_, drift_mutex_;
    std::unordered_map<uint64_t, TaskPtr> tasks_;
    std::condition_variable queue_cv_, queue_not_full_cv_, wake_cv_; std::deque<TaskPtr> callback_queue_;
    std::mutex wake_mutex_; std::atomic<uint64_t> executed_tasks_{0}, cancelled_tasks_{0}, drift_total_ms_{0}, drift_max_ms_{0};
    std::atomic<uint64_t> callback_total_us_{0}, callback_count_{0}, callback_max_us_{0};
    std::atomic<uint64_t> queue_full_count_{0}, dropped_tasks_{0}, blocked_enqueue_count_{0};
    std::vector<uint64_t> drift_samples_; uint64_t drift_histogram_[64]{};
    std::shared_ptr<std::atomic<size_t>> outstanding_tasks_{std::make_shared<std::atomic<size_t>>(0)};
};
#endif
