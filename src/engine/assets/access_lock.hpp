#pragma once

#include <common.h>

#include <atomic>

namespace assets::detail {

// The read/write lock on one asset (AssetRef reads, AssetMut writes), in one word.
//
// Readers come first: a reader only waits while a writer *holds* the lock, never for one that
// is waiting. So a thread may read-lock the same asset twice (`get(h) && get(h)->x`), which
// std::shared_mutex leaves undefined and libc++'s makes a deadlock once a writer queues. The
// price is that a writer waits for a moment with no readers; writes are rare (getMut, and
// freeRetired() checking a guard is gone), reads are short.
//
// Uncontended, a read is one compare-exchange to lock and one fetch_sub to unlock; nothing
// sleeps or wakes unless a writer is involved.
class AccessLock {
    public:
        void lockShared() {
            u32 state = m_state.load(std::memory_order_relaxed);
            while (true) {
                if ((state & kWriter) == 0) {
                    if (m_state.compare_exchange_weak(state, state + 1, std::memory_order_acquire, std::memory_order_relaxed)) {
                        return;
                    }
                    continue;
                }
                m_state.wait(state, std::memory_order_relaxed);
                state = m_state.load(std::memory_order_relaxed);
            }
        }

        void unlockShared() {
            const u32 before = m_state.fetch_sub(1, std::memory_order_release);
            if ((before & kReaders) == 1 && (before & kWaiting) != 0) {
                m_state.notify_all(); // the last reader out, and a writer is asleep
            }
        }

        void lock() {
            u32 state = m_state.load(std::memory_order_relaxed);
            while (true) {
                if ((state & ~kWaiting) == 0) {
                    if (m_state.compare_exchange_weak(state, kWriter, std::memory_order_acquire, std::memory_order_relaxed)) {
                        return;
                    }
                    continue;
                }
                if ((state & kWaiting) == 0) {
                    // Ask the last reader (or the writer) out to wake us.
                    if (!m_state.compare_exchange_weak(state, state | kWaiting, std::memory_order_relaxed)) {
                        continue;
                    }
                    state |= kWaiting;
                }
                m_state.wait(state, std::memory_order_relaxed);
                state = m_state.load(std::memory_order_relaxed);
            }
        }

        void unlock() {
            m_state.store(0, std::memory_order_release);
            m_state.notify_all(); // readers and other writers may be asleep; writes are rare
        }

    private:
        static constexpr u32 kWriter = 1u << 31;
        static constexpr u32 kWaiting = 1u << 30; // a writer sleeps until the readers are gone
        static constexpr u32 kReaders = kWaiting - 1;

        std::atomic<u32> m_state{0};
};

} // namespace assets::detail
