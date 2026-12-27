#include "scheduler/scheduler.h"
#include "common/time_util.h"
#include "logging/logger.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <limits>
#include <stdexcept>
#if defined(__linux__)
#include <pthread.h>
#endif

namespace {
std::atomic<uint64_t> g_task_id{1};
void update_max(std::atomic<uint64_t>& target, uint64_t value) {
    uint64_t current = target.load(std::memory_order_relaxed);
    while (current < value && !target.compare_exchange_weak(current, value, std::memory_order_relaxed)) {}
}
void set_thread_name(const std::string& name) {
#if defined(__linux__)
    pthread_setname_np(pthread_self(), name.substr(0, 15).c_str());
#else
    (void)name;
#endif
}
}
Scheduler::Scheduler() : Scheduler(SchedulerConfig{}) {}
Scheduler::Scheduler(const SchedulerConfig& config) : config_(config), wheel_(config.wheel) {
    if (config_.callback_threads == 0 || config_.callback_threads > config_.max_callback_threads || config_.max_callback_threads == 0)
        throw std::invalid_argument("callback_threads must be within [1, max_callback_threads]");
    if (config_.max_queue_size == 0) throw std::invalid_argument("max_queue_size must be positive");
    if (config_.max_tasks == 0) throw std::invalid_argument("max_tasks must be positive");
}
Scheduler::~Scheduler() { try { stop(StopMode::graceful); } catch (...) {} }
uint64_t Scheduler::next_task_id() { return g_task_id.fetch_add(1, std::memory_order_relaxed); }
void Scheduler::start() {
    std::lock_guard<std::mutex> stop_guard(stop_mutex_);
    std::lock_guard<std::mutex> lifecycle(lifecycle_mutex_);
    if (running_.load(std::memory_order_acquire)) return;
    stopping_.store(false, std::memory_order_release); drain_workers_.store(true, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    try {
        workers_.reserve(config_.callback_threads);
        for (size_t i = 0; i < config_.callback_threads; ++i) workers_.emplace_back(&Scheduler::worker_loop, this);
        thread_ = std::thread(&Scheduler::run_loop, this);
    } catch (...) {
        running_.store(false, std::memory_order_release); stopping_.store(true, std::memory_order_release);
        drain_workers_.store(false, std::memory_order_release); queue_cv_.notify_all(); queue_not_full_cv_.notify_all();
        for (auto& worker : workers_) if (worker.joinable()) worker.join();
        workers_.clear(); throw;
    }
}
void Scheduler::stop() { stop(StopMode::graceful); }
void Scheduler::stop(StopMode mode) {
    std::lock_guard<std::mutex> stop_guard(stop_mutex_);
    {
        std::lock_guard<std::mutex> lifecycle(lifecycle_mutex_);
        const bool was_running = running_.exchange(false, std::memory_order_acq_rel);
        if (!was_running && workers_.empty() && !thread_.joinable()) {
            std::lock_guard<std::mutex> tasks_lock(tasks_mutex_);
            if (tasks_.empty()) return;
        }
        stopping_.store(true, std::memory_order_release);
        if (mode == StopMode::immediate) drain_workers_.store(false, std::memory_order_release);
    }
    wake_cv_.notify_all(); queue_cv_.notify_all(); queue_not_full_cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    std::list<TaskPtr> wheel_tasks;
    { std::lock_guard<std::mutex> lock(wheel_mutex_); wheel_tasks = wheel_.clear(); }
    for (const auto& task : wheel_tasks) {
        if (!task) continue;
        TaskStatus expected = TaskStatus::pending;
        if (task->status_.compare_exchange_strong(expected, TaskStatus::cancelled, std::memory_order_acq_rel)) cancelled_tasks_.fetch_add(1, std::memory_order_relaxed);
    }
    if (mode == StopMode::immediate) {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        for (const auto& task : callback_queue_) if (task) {
            TaskStatus expected = TaskStatus::pending;
            if (task->status_.compare_exchange_strong(expected, TaskStatus::cancelled, std::memory_order_acq_rel)) cancelled_tasks_.fetch_add(1, std::memory_order_relaxed);
        }
        callback_queue_.clear();
    } else drain_workers_.store(true, std::memory_order_release);
    queue_cv_.notify_all(); queue_not_full_cv_.notify_all();
    for (auto& worker : workers_) if (worker.joinable()) worker.join();
    workers_.clear();
    { std::lock_guard<std::mutex> lock(tasks_mutex_);
      for (auto& entry : tasks_) {
          TaskStatus expected = TaskStatus::pending;
          if (entry.second->status_.compare_exchange_strong(expected, TaskStatus::cancelled, std::memory_order_acq_rel)) cancelled_tasks_.fetch_add(1, std::memory_order_relaxed);
      }
      tasks_.clear();
    }
}
uint64_t Scheduler::add_delay_task(uint64_t delay_ms, TaskCallback cb) { return add_task(delay_ms, 0, std::move(cb)); }
uint64_t Scheduler::add_loop_task(uint64_t interval_ms, TaskCallback cb) { return add_task(interval_ms, interval_ms, std::move(cb)); }
uint64_t Scheduler::add_task(uint64_t delay_ms, uint64_t interval_ms, TaskCallback cb) {
    if (!cb) throw std::invalid_argument("task callback must not be empty");
    if (interval_ms > 0 && delay_ms == 0) throw std::invalid_argument("loop interval must be positive");
    if (delay_ms == 0) throw std::invalid_argument("delay must be positive");
    if (delay_ms > UINT64_MAX - GetSteadyMs()) throw std::invalid_argument("task deadline overflow");
    std::lock_guard<std::mutex> lifecycle(lifecycle_mutex_);
    if (stopping_.load(std::memory_order_acquire)) throw std::runtime_error("scheduler is stopping; task rejected");
    size_t current = outstanding_tasks_->load(std::memory_order_relaxed);
    for (;;) {
        if (current >= config_.max_tasks) throw std::runtime_error("scheduler max_tasks limit reached");
        if (outstanding_tasks_->compare_exchange_weak(current, current + 1, std::memory_order_acq_rel)) break;
    }
    const auto counter = outstanding_tasks_;
    TaskPtr task;
    const uint64_t id = next_task_id();
    try {
        task = TaskPtr(new Task(id, GetSteadyMs() + delay_ms, interval_ms, std::move(cb)), [counter](Task* ptr) {
            delete ptr; counter->fetch_sub(1, std::memory_order_acq_rel);
        });
        { std::lock_guard<std::mutex> lock(tasks_mutex_); tasks_.emplace(id, task); }
    } catch (...) {
        if (!task) outstanding_tasks_->fetch_sub(1, std::memory_order_acq_rel);
        throw;
    }
    { std::lock_guard<std::mutex> lock(wheel_mutex_); wheel_.add_task(task); }
    wake_cv_.notify_one(); return id;
}
bool Scheduler::cancel_task(uint64_t task_id) {
    { std::lock_guard<std::mutex> lock(tasks_mutex_); auto it = tasks_.find(task_id); if (it == tasks_.end()) return false;
      TaskStatus expected = TaskStatus::pending;
      if (!it->second->status_.compare_exchange_strong(expected, TaskStatus::cancelled, std::memory_order_acq_rel)) return false;
      tasks_.erase(it);
    }
    cancelled_tasks_.fetch_add(1, std::memory_order_relaxed); wake_cv_.notify_one(); queue_cv_.notify_all(); return true;
}
void Scheduler::run_loop() {
    set_thread_name("tw-scheduler"); const auto tick_duration = std::chrono::milliseconds(config_.wheel.tick_ms);
    auto next = std::chrono::steady_clock::now();
    while (running_.load(std::memory_order_acquire)) {
        next += tick_duration;
        std::list<TaskPtr> expired; { std::lock_guard<std::mutex> lock(wheel_mutex_); wheel_.tick(GetSteadyMs()); expired = wheel_.get_expired(); } enqueue_expired(expired);
        std::unique_lock<std::mutex> lock(wake_mutex_);
        wake_cv_.wait_until(lock, next, [this] { return !running_.load(std::memory_order_acquire); });
    }
    std::list<TaskPtr> expired;
    { std::lock_guard<std::mutex> lock(wheel_mutex_); wheel_.tick(GetSteadyMs()); expired = wheel_.get_expired(); }
    enqueue_expired(expired);
}
void Scheduler::enqueue_expired(std::list<TaskPtr>& tasks) {
    if (tasks.empty()) return;
    std::unique_lock<std::mutex> lock(queue_mutex_);
    for (const auto& task : tasks) {
        if (!task || task->status() != TaskStatus::pending) continue;
        if (config_.queue_full_policy == QueueFullPolicy::BLOCK) {
            if (callback_queue_.size() >= config_.max_queue_size) { queue_full_count_.fetch_add(1, std::memory_order_relaxed); blocked_enqueue_count_.fetch_add(1, std::memory_order_relaxed); }
            queue_not_full_cv_.wait(lock, [this] { return callback_queue_.size() < config_.max_queue_size || stopping_.load(std::memory_order_acquire); });
            if (stopping_.load(std::memory_order_acquire)) continue;
        } else if (callback_queue_.size() >= config_.max_queue_size) {
            queue_full_count_.fetch_add(1, std::memory_order_relaxed);
            if (config_.queue_full_policy == QueueFullPolicy::DROP_NEW) {
                TaskStatus expected = TaskStatus::pending;
                if (task->status_.compare_exchange_strong(expected, TaskStatus::cancelled, std::memory_order_acq_rel)) {
                    cancelled_tasks_.fetch_add(1, std::memory_order_relaxed); dropped_tasks_.fetch_add(1, std::memory_order_relaxed);
                    std::lock_guard<std::mutex> tasks_lock(tasks_mutex_); tasks_.erase(task->task_id_);
                }
                continue;
            }
            auto old = callback_queue_.front(); callback_queue_.pop_front();
            if (old) { TaskStatus expected = TaskStatus::pending;
                if (old->status_.compare_exchange_strong(expected, TaskStatus::cancelled, std::memory_order_acq_rel)) {
                    cancelled_tasks_.fetch_add(1, std::memory_order_relaxed); dropped_tasks_.fetch_add(1, std::memory_order_relaxed);
                    std::lock_guard<std::mutex> tasks_lock(tasks_mutex_); tasks_.erase(old->task_id_);
                }
            }
        }
        callback_queue_.push_back(task);
    }
    queue_cv_.notify_all();
}
void Scheduler::worker_loop() {
    static std::atomic<uint64_t> worker_id{0}; set_thread_name("tw-worker-" + std::to_string(worker_id.fetch_add(1, std::memory_order_relaxed)));
    for (;;) {
        TaskPtr task;
        { std::unique_lock<std::mutex> lock(queue_mutex_);
          queue_cv_.wait(lock, [this] { return !callback_queue_.empty() || stopping_.load(std::memory_order_acquire); });
          if (stopping_.load(std::memory_order_acquire) && !drain_workers_.load(std::memory_order_acquire)) return;
          if (callback_queue_.empty()) { if (stopping_.load(std::memory_order_acquire)) return; continue; }
          task = callback_queue_.front(); callback_queue_.pop_front(); queue_not_full_cv_.notify_one();
        }
        if (!task) continue;
        TaskStatus expected = TaskStatus::pending;
        if (!task->status_.compare_exchange_strong(expected, TaskStatus::running, std::memory_order_acq_rel)) continue;
        execute_task(task);
    }
}
void Scheduler::record_drift(uint64_t drift) {
    drift_total_ms_.fetch_add(drift, std::memory_order_relaxed); update_max(drift_max_ms_, drift);
    size_t bucket = 0; uint64_t value = drift;
    while (value > 0 && bucket < 63) { ++bucket; value >>= 1; }
    std::lock_guard<std::mutex> lock(drift_mutex_); ++drift_histogram_[bucket];
    if (config_.collect_drift_samples) drift_samples_.push_back(drift);
}
void Scheduler::execute_task(const TaskPtr& task) {
    record_drift(GetSteadyMs() > task->exec_ms_ ? GetSteadyMs() - task->exec_ms_ : 0);
    const auto begin = std::chrono::steady_clock::now();
    try { task->run(); }
    catch (const std::exception& ex) { Logger::instance().error(std::string("task callback exception: ") + ex.what()); }
    catch (...) { Logger::instance().error("task callback unknown exception"); }
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin).count();
    const uint64_t duration = elapsed < 0 ? 0 : static_cast<uint64_t>(elapsed);
    callback_total_us_.fetch_add(duration, std::memory_order_relaxed); callback_count_.fetch_add(1, std::memory_order_relaxed); update_max(callback_max_us_, duration);
    executed_tasks_.fetch_add(1, std::memory_order_relaxed);
    if (task->is_loop() && !stopping_.load(std::memory_order_acquire)) {
        if (task->exec_ms_ > UINT64_MAX - task->interval_ms_) { std::lock_guard<std::mutex> lock(tasks_mutex_); tasks_.erase(task->task_id_); return; }
        task->exec_ms_ += task->interval_ms_; task->deadline_tick_ = 0;
        { std::lock_guard<std::mutex> lock(tasks_mutex_); auto it = tasks_.find(task->task_id_);
          if (it == tasks_.end() || task->status() == TaskStatus::cancelled) return;
          task->status_.store(TaskStatus::pending, std::memory_order_release);
        }
        { std::lock_guard<std::mutex> lock(wheel_mutex_); wheel_.add_task(task); }
        wake_cv_.notify_one();
    } else { std::lock_guard<std::mutex> lock(tasks_mutex_); tasks_.erase(task->task_id_); }
}
uint64_t Scheduler::drift_percentile(double q) const {
    std::lock_guard<std::mutex> lock(drift_mutex_);
    if (config_.collect_drift_samples && !drift_samples_.empty()) {
        auto values = drift_samples_; std::sort(values.begin(), values.end());
        const size_t index = static_cast<size_t>(std::ceil(q * values.size())) - 1;
        return values[std::min(index, values.size() - 1)];
    }
    uint64_t total = 0; for (uint64_t n : drift_histogram_) total += n; if (!total) return 0;
    const uint64_t rank = static_cast<uint64_t>(std::ceil(q * total)); uint64_t seen = 0;
    for (size_t i = 0; i < 64; ++i) { seen += drift_histogram_[i]; if (seen >= rank) return i == 63 ? UINT64_MAX : (i == 0 ? 0 : ((uint64_t{1} << i) - 1)); }
    return 0;
}
SchedulerMetrics Scheduler::metrics() const {
    SchedulerMetrics result;
    { std::lock_guard<std::mutex> lock(tasks_mutex_); for (const auto& entry : tasks_) if (entry.second->status() == TaskStatus::pending) ++result.pending_tasks; }
    result.executed_tasks = executed_tasks_.load(std::memory_order_relaxed); result.cancelled_tasks = cancelled_tasks_.load(std::memory_order_relaxed);
    result.scheduling_drift_total_ms = drift_total_ms_.load(std::memory_order_relaxed);
    result.scheduling_drift_avg_ms = result.executed_tasks ? result.scheduling_drift_total_ms / result.executed_tasks : 0;
    result.scheduling_drift_max_ms = drift_max_ms_.load(std::memory_order_relaxed);
    result.scheduling_drift_p50_ms = drift_percentile(.50); result.scheduling_drift_p90_ms = drift_percentile(.90);
    result.scheduling_drift_p95_ms = drift_percentile(.95); result.scheduling_drift_p99_ms = drift_percentile(.99);
    const uint64_t count = callback_count_.load(std::memory_order_relaxed);
    result.callback_avg_duration_us = count ? callback_total_us_.load(std::memory_order_relaxed) / count : 0;
    result.callback_max_duration_us = callback_max_us_.load(std::memory_order_relaxed);
    { std::lock_guard<std::mutex> lock(queue_mutex_); result.queue_length = callback_queue_.size(); }
    result.queue_full_count = queue_full_count_.load(std::memory_order_relaxed); result.dropped_tasks = dropped_tasks_.load(std::memory_order_relaxed);
    result.blocked_enqueue_count = blocked_enqueue_count_.load(std::memory_order_relaxed); return result;
}
TaskStatus Scheduler::task_status(uint64_t task_id) const {
    std::lock_guard<std::mutex> lock(tasks_mutex_); auto it = tasks_.find(task_id);
    return it == tasks_.end() ? TaskStatus::cancelled : it->second->status();
}
