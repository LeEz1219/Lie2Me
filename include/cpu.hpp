#pragma once
#include <algorithm>
#include <cstdlib>
#include <string_view>
#include <thread>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#ifdef __linux__
#include <sched.h>
#endif

namespace sl {
// Limit the number of separate glibc heaps across the inference workers.
// Leave its allocation threshold adaptive so image buffers can be reused.
// This is process-local and applied once before starting any workers.
inline void configureInferenceMemory() {
#ifdef __GLIBC__
    const char *tuning = std::getenv("GLIBC_TUNABLES");
    if (!std::getenv("MALLOC_ARENA_MAX") && !std::getenv("MALLOC_ARENA_TEST") &&
        (!tuning || std::string_view(tuning).find("glibc.malloc.") == std::string_view::npos))
        mallopt(M_ARENA_MAX, 8);
#endif
}

inline void releaseInferenceMemory() {
#ifdef __GLIBC__
    // Called after model loading and desktop teardown, never in the frame loop.
    malloc_trim(0);
#endif
}

inline int availableProcessors() {
#ifdef __linux__
    cpu_set_t allowed;
    if (sched_getaffinity(0, sizeof(allowed), &allowed) == 0)
        return std::max(1, CPU_COUNT(&allowed));
#endif
    return std::max(1, int(std::thread::hardware_concurrency()));
}
} // namespace sl
