#include "time_wheel/time_wheel.h"
#include "common/time_util.h"
#include <limits>
#include <stdexcept>

HierarchicalTimeWheel::HierarchicalTimeWheel(const TimeWheelConfig& config)
    : config_(config), current_tick_(0), epoch_ms_(GetSteadyMs()) {
    if (config_.tick_ms == 0 || config_.wheel_sizes.empty()) throw std::invalid_argument("invalid time wheel configuration");
    uint64_t range = 1;
    for (uint32_t size : config_.wheel_sizes) {
        if (size < 2) throw std::invalid_argument("wheel capacity must be at least 2");
        if (range > UINT64_MAX / size) throw std::invalid_argument("time wheel range overflows uint64_t");
        range *= size;
        wheels_.emplace_back(size);
    }
}
uint64_t HierarchicalTimeWheel::max_range_ticks() const {
    uint64_t range = 1;
    for (uint32_t size : config_.wheel_sizes) {
        if (range > UINT64_MAX / size) return UINT64_MAX;
        range *= size;
    }
    return range;
}
void HierarchicalTimeWheel::place(const TaskPtr& task) {
    if (!task || task->status() == TaskStatus::cancelled) return;
    if (task->deadline_tick_ <= current_tick_) { expired_.push_back(task); return; }
    const uint64_t delta = task->deadline_tick_ - current_tick_;
    if (delta >= max_range_ticks()) { overflow_[task->deadline_tick_].push_back(task); return; }
    uint64_t span = 1;
    for (size_t level = 0; level < wheels_.size(); ++level) {
        const uint64_t range = span * wheels_[level].size();
        if (delta < range || level + 1 == wheels_.size()) {
            wheels_[level][static_cast<size_t>((task->deadline_tick_ / span) % wheels_[level].size())].push_back(task);
            return;
        }
        span = range;
    }
    overflow_[task->deadline_tick_].push_back(task);
}
void HierarchicalTimeWheel::add_task(const TaskPtr& task) {
    if (!task) return;
    if (task->deadline_tick_ == 0) {
        const uint64_t relative = task->exec_ms_ > epoch_ms_ ? task->exec_ms_ - epoch_ms_ : 0;
        task->deadline_tick_ = relative / config_.tick_ms + (relative % config_.tick_ms != 0);
    }
    if (task->deadline_tick_ <= current_tick_) task->deadline_tick_ = current_tick_ + 1;
    place(task);
}
void HierarchicalTimeWheel::cascade(size_t level) {
    if (level >= wheels_.size()) return;
    uint64_t span = 1;
    for (size_t i = 0; i < level; ++i) span *= wheels_[i].size();
    auto& slot = wheels_[level][static_cast<size_t>((current_tick_ / span) % wheels_[level].size())];
    auto tasks = std::move(slot); slot.clear();
    for (const auto& task : tasks) place(task);
}
void HierarchicalTimeWheel::tick() { tick(GetSteadyMs()); }
void HierarchicalTimeWheel::tick(uint64_t now_ms) {
    const uint64_t target = now_ms > epoch_ms_ ? (now_ms - epoch_ms_) / config_.tick_ms : 0;
    while (current_tick_ < target) {
        ++current_tick_;
        for (size_t level = 1; level < wheels_.size(); ++level) {
            uint64_t span = 1;
            for (size_t i = 0; i < level; ++i) span *= wheels_[i].size();
            if (current_tick_ % span == 0) cascade(level); else break;
        }
        auto& slot = wheels_[0][static_cast<size_t>(current_tick_ % wheels_[0].size())];
        auto tasks = std::move(slot); slot.clear();
        for (const auto& task : tasks) {
            if (!task || task->status() == TaskStatus::cancelled) continue;
            if (task->deadline_tick_ <= current_tick_) expired_.push_back(task); else place(task);
        }
        const uint64_t range = max_range_ticks();
        const uint64_t horizon = current_tick_ > UINT64_MAX - (range - 1) ? UINT64_MAX : current_tick_ + range - 1;
        auto end = overflow_.upper_bound(horizon);
        for (auto it = overflow_.begin(); it != end;) {
            auto pending = std::move(it->second); it = overflow_.erase(it);
            for (const auto& task : pending) place(task);
        }
    }
}
std::list<TaskPtr> HierarchicalTimeWheel::get_expired() { std::list<TaskPtr> result; result.swap(expired_); return result; }
std::list<TaskPtr> HierarchicalTimeWheel::clear() {
    std::list<TaskPtr> result;
    for (auto& level : wheels_) for (auto& slot : level) result.splice(result.end(), slot);
    for (auto& entry : overflow_) result.splice(result.end(), entry.second);
    result.splice(result.end(), expired_); overflow_.clear(); return result;
}
