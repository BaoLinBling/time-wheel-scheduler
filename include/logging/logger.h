#ifndef LOGGER_H
#define LOGGER_H
#include <functional>
#include <mutex>
#include <string>

class Logger {
public:
    using Sink = std::function<void(const std::string&)>;
    static Logger& instance(); void set_sink(Sink sink);
    void info(const std::string& message); void warn(const std::string& message); void error(const std::string& message);
private:
    Logger() = default; void write(const char* level, const std::string& message);
    std::mutex mutex_; Sink sink_;
};
#endif
