#include <iostream>
#include "scheduler/scheduler.h"
#include "logging/logger.h"

int main() {
    Logger::instance().info("C++17 hierarchical time wheel scheduler started");
    Scheduler scheduler; scheduler.start();
    scheduler.add_delay_task(2000, [] { Logger::instance().info("2s task executed"); });
    scheduler.add_delay_task(5000, [] { Logger::instance().info("5s task executed"); });
    Logger::instance().info("按回车键退出..."); std::cin.get(); scheduler.stop(StopMode::graceful);
    Logger::instance().info("scheduler stopped"); return 0;
}
