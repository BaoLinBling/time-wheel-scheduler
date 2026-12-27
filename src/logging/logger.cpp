#include "logging/logger.h"
#include <iostream>

Logger& Logger::instance() { static Logger logger; return logger; }
void Logger::set_sink(Sink sink) { std::lock_guard<std::mutex> lock(mutex_); sink_ = std::move(sink); }
void Logger::write(const char* level, const std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_); const std::string line = std::string("[") + level + "] " + message;
    if (sink_) sink_(line); else std::clog << line << std::endl;
}
void Logger::info(const std::string& message) { write("INFO", message); }
void Logger::warn(const std::string& message) { write("WARN", message); }
void Logger::error(const std::string& message) { write("ERROR", message); }
