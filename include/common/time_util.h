#ifndef TIME_UTIL_H
#define TIME_UTIL_H
#include <chrono>
#include <cstdint>

inline uint64_t GetCurrentMs() { return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()); }
inline uint64_t GetSteadyMs() { return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }

#endif
