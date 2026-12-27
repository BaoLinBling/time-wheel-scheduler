#ifndef TIME_WHEEL_H
#define TIME_WHEEL_H
#include <cstdint>
#include <list>
#include <map>
#include <vector>
#include "task/task.h"

struct TimeWheelConfig { uint64_t tick_ms = 1000; std::vector<uint32_t> wheel_sizes{60, 60, 24}; };
class HierarchicalTimeWheel {
public:
    explicit HierarchicalTimeWheel(const TimeWheelConfig& config = TimeWheelConfig());
    void tick(); void tick(uint64_t now_ms); void add_task(const TaskPtr& task);
    std::list<TaskPtr> get_expired(); std::list<TaskPtr> clear();
    uint64_t current_tick() const { return current_tick_; }
    uint64_t tick_ms() const { return config_.tick_ms; }
private:
    void cascade(size_t level); void place(const TaskPtr& task); uint64_t max_range_ticks() const;
    TimeWheelConfig config_; std::vector<std::vector<std::list<TaskPtr>>> wheels_;
    std::map<uint64_t, std::list<TaskPtr>> overflow_; std::list<TaskPtr> expired_;
    uint64_t current_tick_; uint64_t epoch_ms_;
};
using TimeWheel = HierarchicalTimeWheel;
#endif
