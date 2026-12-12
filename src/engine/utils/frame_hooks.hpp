#pragma once

#include <common.h>

#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

namespace utils {

// Work that must run once per frame on the frame thread, before the app's own frame() -- the
// asset library's update() is the built-in one. app::Context owns one and app::Application
// runs it at the start of every frame; a system registers itself with add() and keeps the
// returned Handle, so destroying the system unregisters it (no dangling hook to forget).
//
// Lives in utils/, not app/, so systems below app/ (assets/) can register without depending
// on it. Frame thread only: add(), Handle::reset() and run() are not synchronized.
class FrameHooks {
    public:
        class Handle {
            public:
                Handle() = default;
                Handle(Handle&& other) noexcept : m_hooks(std::exchange(other.m_hooks, nullptr)), m_id(other.m_id) {}
                Handle& operator=(Handle&& other) noexcept {
                    if (this != &other) {
                        reset();
                        m_hooks = std::exchange(other.m_hooks, nullptr);
                        m_id = other.m_id;
                    }
                    return *this;
                }
                Handle(const Handle&) = delete;
                Handle& operator=(const Handle&) = delete;
                ~Handle() { reset(); }

                // Unregisters. Safe from inside a hook, including the hook's own.
                void reset() {
                    if (m_hooks != nullptr) {
                        std::exchange(m_hooks, nullptr)->remove(m_id);
                    }
                }
                explicit operator bool() const { return m_hooks != nullptr; }

            private:
                friend class FrameHooks;
                Handle(FrameHooks* hooks, u64 id) : m_hooks(hooks), m_id(id) {}

                FrameHooks* m_hooks = nullptr;
                u64 m_id = 0;
        };

        FrameHooks() = default;
        FrameHooks(const FrameHooks&) = delete; // Handles point at this object
        FrameHooks& operator=(const FrameHooks&) = delete;

        // Runs `hook` every run(), in the order added, until the Handle is reset or destroyed.
        // The FrameHooks must outlive the Handle.
        [[nodiscard]] Handle add(std::function<void()> hook) {
            const u64 id = m_next_id++;
            m_hooks.push_back({id, std::move(hook)});
            return Handle(this, id);
        }

        // Hooks added during run() first run next time; hooks removed during run() don't run.
        void run() {
            const usize count = m_hooks.size();
            m_running = true;
            for (usize i = 0; i < count; i++) {
                if (m_hooks[i].fn) {
                    std::function<void()> hook = m_hooks[i].fn; // a hook may add (and reallocate) or remove
                    hook();
                }
            }
            m_running = false;
            std::erase_if(m_hooks, [](const Entry& entry) { return !entry.fn; });
        }

        usize size() const {
            return static_cast<usize>(std::ranges::count_if(m_hooks, [](const Entry& entry) { return static_cast<bool>(entry.fn); }));
        }

    private:
        struct Entry {
                u64 id = 0;
                std::function<void()> fn;
        };

        void remove(u64 id) {
            for (Entry& entry : m_hooks) {
                if (entry.id == id) {
                    entry.fn = nullptr; // erased after run(), so indices stay valid while running
                }
            }
            if (!m_running) {
                std::erase_if(m_hooks, [](const Entry& entry) { return !entry.fn; });
            }
        }

        std::vector<Entry> m_hooks;
        u64 m_next_id = 1;
        bool m_running = false;
};

} // namespace utils
