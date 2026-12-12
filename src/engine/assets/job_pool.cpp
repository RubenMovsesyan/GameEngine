#include <engine/assets/job_pool.hpp>

namespace assets {

JobPool::JobPool(u32 threads) {
    m_threads.reserve(threads);
    for (u32 i = 0; i < threads; i++) {
        m_threads.emplace_back([this] { workerLoop(); });
    }
}

JobPool::~JobPool() {
    {
        std::lock_guard lock(m_mutex);
        m_stopping = true;
        m_queue.clear();
        m_order_of.clear();
    }
    m_wake.notify_all();
    for (std::thread& thread : m_threads) {
        thread.join();
    }
}

JobPool::JobId JobPool::enqueue(i32 priority, std::function<void()> job) {
    JobId id = 0;
    {
        std::lock_guard lock(m_mutex);
        id = m_next_id++;
        const i64 order = -static_cast<i64>(priority);
        m_queue.emplace(Order{order, id}, std::move(job));
        m_order_of.emplace(id, order);
    }
    m_wake.notify_one();
    return id;
}

bool JobPool::cancel(JobId id) {
    std::function<void()> dropped; // destroyed outside the lock
    std::lock_guard lock(m_mutex);
    const auto it = m_order_of.find(id);
    if (it == m_order_of.end()) {
        return false;
    }
    auto node = m_queue.extract(Order{it->second, id});
    dropped = std::move(node.mapped());
    m_order_of.erase(it);
    return true;
}

void JobPool::setPriority(JobId id, i32 priority) {
    std::lock_guard lock(m_mutex);
    const auto it = m_order_of.find(id);
    if (it == m_order_of.end()) {
        return;
    }
    auto node = m_queue.extract(Order{it->second, id});
    it->second = -static_cast<i64>(priority);
    node.key() = Order{it->second, id};
    m_queue.insert(std::move(node));
}

void JobPool::setPaused(bool paused) {
    {
        std::lock_guard lock(m_mutex);
        if (m_paused == paused) {
            return;
        }
        m_paused = paused;
    }
    m_wake.notify_all();
}

usize JobPool::queued() const {
    std::lock_guard lock(m_mutex);
    return m_queue.size();
}

void JobPool::workerLoop() {
    while (true) {
        std::function<void()> job;
        {
            std::unique_lock lock(m_mutex);
            m_wake.wait(lock, [this] { return m_stopping || (!m_paused && !m_queue.empty()); });
            if (m_stopping) {
                return;
            }
            auto node = m_queue.extract(m_queue.begin());
            m_order_of.erase(node.key().second);
            job = std::move(node.mapped());
        }
        job();
    }
}

} // namespace assets
