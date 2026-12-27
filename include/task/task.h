#ifndef TASK_H
#define TASK_H
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>

enum class TaskStatus : uint8_t { pending, running, cancelled };
using TaskCallback = std::function<void()>;
class Task {
public:
    uint64_t task_id_;
    uint64_t exec_ms_;
    uint64_t interval_ms_;
    TaskCallback cb_;
    std::atomic<TaskStatus> status_;
    uint64_t deadline_tick_;
    Task(uint64_t id, uint64_t exec_ms, uint64_t interval, TaskCallback cb)
        : task_id_(id), exec_ms_(exec_ms), interval_ms_(interval), cb_(std::move(cb)), status_(TaskStatus::pending), deadline_tick_(0) {}
    void run() { if (cb_) cb_(); }
    bool is_loop() const { return interval_ms_ > 0; }
    TaskStatus status() const { return status_.load(std::memory_order_acquire); }
};
using TaskPtr = std::shared_ptr<Task>;
#endif
