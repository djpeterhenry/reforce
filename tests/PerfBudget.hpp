#pragma once
// Time budgets in tests (GPU / CPU milliseconds). On a real Mac they are checked. With REFORCE_NO_PERF_BUDGETS set
// (CI: a virtual GPU whose timings mean nothing) a missed budget is only reported.
#include <cstdlib>

#include <doctest/doctest.h>

#define PERF_BUDGET(expr)                                                         \
    do {                                                                          \
        if (!std::getenv("REFORCE_NO_PERF_BUDGETS")) {                            \
            CHECK(expr);                                                          \
        } else if (!(expr)) {                                                     \
            MESSAGE("time budget missed (not enforced here): " #expr);            \
        }                                                                         \
    } while (0)

#include <algorithm>
#include <limits>

// A worst-frame time that a pause of the test (another process, ctest -j 8, the live app on the same Mac) cannot fail
// by itself: `measure()` runs the whole stretch and returns its worst frame (ms); it runs up to `tries` times, stopping
// once a try is within `budget`, and the best try's worst counts. A frame that is really slow is slow every time and
// still fails; a one-off preemption (dragon: 10.4 ms against 0.86 ms average, 2026-11-29) does not.
template <class F>
double bestWorstMs(F&& measure, double budget, int tries = 3) {
    double best = std::numeric_limits<double>::infinity();
    for (int i = 0; i < tries && !(best < budget); ++i) best = std::min(best, double(measure()));
    return best;
}
