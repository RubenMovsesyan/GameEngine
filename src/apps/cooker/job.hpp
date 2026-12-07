#pragma once

#include <atomic>
#include <cassert>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>

namespace cooker {

// One piece of work on its own thread, polled from the frame thread: start() it, take() the
// result once it's done. The window never waits on it -- except ~Job(), which asks it to stop
// (the work sees its std::stop_token) and joins.
//
//   m_scan.start([root](std::stop_token stop) { return cook::listSourceImages(root, ..., stop); });
//   ...every frame:  if (auto files = m_scan.take()) { ... }
//
// The work must not call sg_* (sokol_gfx is frame-thread only). Frame thread only.
template <typename T>
class Job {
    public:
        Job() = default;
        Job(const Job&) = delete;
        Job& operator=(const Job&) = delete;

        // `work` is T(std::stop_token). Only while not running().
        template <typename F>
        void start(F work) {
            assert(!running());
            m_done.store(false, std::memory_order_relaxed);
            m_thread = std::jthread([this, work = std::move(work)](std::stop_token stop) mutable {
                m_result.emplace(work(stop));
                m_done.store(true, std::memory_order_release);
            });
        }

        // Started and not yet taken (it may have finished).
        bool running() const { return m_thread.joinable(); }

        // Asks the work to stop early; it still finishes and its result is still taken.
        void requestStop() { m_thread.request_stop(); }

        // The result once the work is done (and the job no longer running()); nullopt before.
        std::optional<T> take() {
            if (!m_thread.joinable() || !m_done.load(std::memory_order_acquire)) {
                return std::nullopt;
            }
            m_thread.join();
            return std::exchange(m_result, std::nullopt);
        }

    private:
        std::optional<T> m_result;
        std::atomic<bool> m_done{false};
        std::jthread m_thread; // last: stopped and joined before the members above go away
};

} // namespace cooker
