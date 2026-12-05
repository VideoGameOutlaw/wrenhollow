// A tiny test harness: CHECK records failures, the main() of each test file
// returns non-zero if any check failed.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <string>

namespace check {
inline int failures = 0;
inline int passes = 0;
}  // namespace check

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (cond) {                                                                 \
            ++check::passes;                                                        \
        } else {                                                                    \
            ++check::failures;                                                      \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                           \
    } while (0)

#define CHECK_EQ(a, b)                                                                       \
    do {                                                                                     \
        auto check_a_ = (a);                                                                 \
        auto check_b_ = (b);                                                                 \
        if (check_a_ == check_b_) {                                                          \
            ++check::passes;                                                                 \
        } else {                                                                             \
            ++check::failures;                                                               \
            std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, \
                         (long long)check_a_, (long long)check_b_);                          \
        }                                                                                    \
    } while (0)

inline int check_report(const char* name) {
    std::printf("%s: %d checks passed, %d failed\n", name, check::passes, check::failures);
    return check::failures == 0 ? 0 : 1;
}

// Scales randomized test sizes: WH_TEST_SCALE=0.1 for slow sanitizer builds.
inline double test_scale() {
    const char* s = std::getenv("WH_TEST_SCALE");
    return s ? std::atof(s) : 1.0;
}
