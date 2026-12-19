#pragma once
#include "common.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace sl::detail {
using Image = std::shared_ptr<const Frame>;

// A brief inference spike should not force a whole-file replay. Allow up
// to two extra frames when the waiting video spans at most 140 ms, leaving
// a nominal 100 ms for tracking before the lip reader's 240 ms deadline.
inline bool allowTrackingBurst(size_t extra, const Image &oldest, const Image &incoming) {
    const double age = incoming->t - oldest->t;
    return extra < 2 && age >= 0. && age <= .14;
}

template <typename T> class Channel {
    using AllowExtra = bool (*)(size_t, const T &, const T &);
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<T> queue;
    const size_t limit;
    const AllowExtra allowExtra;
    bool ended = false;

  public:
    explicit Channel(size_t capacity, AllowExtra burst = nullptr) : limit(capacity), allowExtra(burst) {
        if (!capacity)
            throw std::invalid_argument("A stream queue must have room for at least one item.");
    }
    std::atomic<size_t> peak{0};
    bool send(T value, bool wait, bool replace = false) {
        std::unique_lock lock(mutex);
        if (wait)
            cv.wait(lock, [&] { return queue.size() < limit || ended; });
        if (ended)
            return false;
        // Blocking producers use the nominal bound. Only a nonblocking
        // producer can request brief headroom, while still holding the lock.
        if (queue.size() >= limit &&
            !(allowExtra && !wait && allowExtra(queue.size() - limit, queue.front(), value))) {
            if (!replace)
                return false;
            queue.pop_front();
        }
        queue.push_back(std::move(value));
        if (queue.size() > peak)
            peak = queue.size();
        cv.notify_all();
        return true;
    }
    bool receive(T &v) {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return ended || !queue.empty(); });
        if (queue.empty())
            return false;
        v = std::move(queue.front());
        queue.pop_front();
        cv.notify_all();
        return true;
    }
    size_t pending() {
        std::lock_guard lock(mutex);
        return queue.size();
    }
    void close() {
        std::lock_guard lock(mutex);
        ended = true;
        cv.notify_all();
    }
};
} // namespace sl::detail
