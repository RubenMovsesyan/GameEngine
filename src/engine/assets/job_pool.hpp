#pragma once

#include <common.h>

#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace assets {

// Fixed worker threads over one priority queue. Jobs must not touch sokol (sg_*).
class JobPool {
    public:
        using JobId = u64; // 0 = none

        explicit JobPool(u32 threads);
        // Drops queued jobs, finishes running ones, joins.
        ~JobPool();

        JobPool(const JobPool&) = delete;
        JobPool& operator=(const JobPool&) = delete;

        // Higher priority first; FIFO within one priority.
        JobId enqueue(i32 priority, std::function<void()> job);
        // false once the job has started (or finished): it can no longer be stopped.
        bool cancel(JobId id);
        void setPriority(JobId id, i32 priority);
        // Paused workers finish what they are running but start nothing new.
        void setPaused(bool paused);

        usize queued() const;
        u32 threadCount() const { return static_cast<u32>(m_threads.size()); }

    private:
        using Order = std::pair<i64, JobId>; // (-priority, id)

        void workerLoop();

        mutable std::mutex m_mutex;
        std::condition_variable m_wake;
        std::map<Order, std::function<void()>> m_queue;
        std::unordered_map<JobId, i64> m_order_of; // queued jobs only
        JobId m_next_id = 1;
        bool m_paused = false;
        bool m_stopping = false;
        std::vector<std::thread> m_threads;
};

} // namespace assets
