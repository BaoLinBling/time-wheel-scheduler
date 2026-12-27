#include "scheduler/scheduler.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

static void print_metrics(const SchedulerMetrics& m) {
    std::cout << "executed=" << m.executed_tasks << " pending=" << m.pending_tasks << " cancelled=" << m.cancelled_tasks
              << " drift_avg_ms=" << m.scheduling_drift_avg_ms << " drift_max_ms=" << m.scheduling_drift_max_ms
              << " drift_p50_ms=" << m.scheduling_drift_p50_ms << " drift_p90_ms=" << m.scheduling_drift_p90_ms
              << " drift_p95_ms=" << m.scheduling_drift_p95_ms << " drift_p99_ms=" << m.scheduling_drift_p99_ms
              << " callback_avg_us=" << m.callback_avg_duration_us << " callback_max_us=" << m.callback_max_duration_us
              << " queue_length=" << m.queue_length << " queue_full=" << m.queue_full_count
              << " dropped=" << m.dropped_tasks << " blocked=" << m.blocked_enqueue_count << '\n';
}
int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "--cancel";
    const size_t task_count = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 100000;
    const size_t producers_count = argc > 3 ? std::strtoull(argv[3], nullptr, 10) : 8;
    if (!task_count || !producers_count) return 2;
    SchedulerConfig config; config.wheel.tick_ms = 5; config.callback_threads = 4;
    config.max_tasks = std::max<size_t>(task_count + 16, 1000);
    config.max_queue_size = mode == "--drift" ? task_count + 1 : 1024;
    config.collect_drift_samples = mode == "--drift";
    if (mode == "--queue-full") { config.callback_threads = 1; config.max_queue_size = 16; config.queue_full_policy = QueueFullPolicy::DROP_NEW; }
    else if (mode != "--cancel" && mode != "--drift") { std::cerr << "usage: " << argv[0] << " [--cancel|--drift|--queue-full] [tasks] [producers]\n"; return 2; }
    Scheduler scheduler(config); scheduler.start(); std::atomic<size_t> completed{0};
    const auto begin = std::chrono::steady_clock::now(); std::vector<std::thread> producers;
    for (size_t p = 0; p < producers_count; ++p) producers.emplace_back([&, p] {
        for (size_t i = p; i < task_count; i += producers_count) {
            try {
                auto id = scheduler.add_delay_task(mode == "--cancel" ? 60000 : 20, [&] {
                    if (mode == "--queue-full") std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    completed.fetch_add(1, std::memory_order_relaxed);
                });
                if (mode == "--cancel" && (i & 1U) == 0) scheduler.cancel_task(id);
            } catch (const std::exception& ex) { (void)ex; }
        }
    });
    for (auto& producer : producers) producer.join();
    if (mode == "--drift") {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (completed.load(std::memory_order_relaxed) < task_count && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } else if (mode == "--queue-full") {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin).count();
    std::cout << "mode=" << mode << " submitted=" << task_count << " producers=" << producers_count
              << " completed=" << completed.load() << " elapsed_ms=" << elapsed
              << " submit_ops_per_sec=" << (elapsed > 0 ? task_count * 1000 / static_cast<size_t>(elapsed) : 0) << '\n';
    print_metrics(scheduler.metrics()); scheduler.stop(StopMode::immediate); return 0;
}
