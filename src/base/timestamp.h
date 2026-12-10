#pragma once

#include <time.h>

#include <cstdint>

namespace mini_redis {

// 单调时钟微秒，用 CLOCK_MONOTONIC，不受系统时间调整影响
inline int64_t nowMicros() {
    struct timespec ts;
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

} // namespace mini_redis