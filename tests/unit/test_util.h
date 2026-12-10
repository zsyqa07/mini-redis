#pragma once

#include <cstdio>
#include <cstdlib>

// 最小断言宏：失败时打印位置并退出（退出码非 0，ctest 判为失败）。
// 刻意不引入 gtest：测试只依赖标准库，clone 下来就能跑。
#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                       \
        }                                                                       \
    } while (0)
