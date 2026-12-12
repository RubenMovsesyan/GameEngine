#pragma once

#include <engine/assets/access_lock.hpp>
#include <engine/assets/asset_names.hpp>
#include <engine/assets/asset_path.hpp>
#include <engine/assets/handle.hpp>
#include <engine/assets/job_pool.hpp>
#include <engine/assets/pack.hpp>
#include <engine/utils/frame_hooks.hpp>

#include <common.h>
#include <rlog.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <concepts>
#include <condition_variable>
#include <deque>
#include <expected>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <string>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine {
struct Assets; // <idl/engine.hpp>
}
namespace config {
class Project; // <engine/config/project.hpp>
}

namespace assets {

template <typename T>
using Result = std::expected<T, std::string>; // error = message for the log

enum class AssetState : u8 {
    Unloaded,  // known, not resident; loads again when next retained
    Loading,   // queued for, or running on, a worker
    Uploading, // decoded; waiting for its turn on the frame thread
    Ready,
    Failed,
};

// Any i32 works (a game can feed it -distance); higher loads first.
namespace priority {
inline constexpr i32 Background = -1000;
inline constexpr i32 Normal = 0;
inline constexpr i32 High = 1000;
} // namespace priority

// Which file a name loads (the project file's assets.mode).
enum class AssetMode : u8 {
    Source, // the source file, always
    // The cooked file (names.cooked()) when it exists, the GPU can sample it and it is fresh;
    // otherwise the source. The loaders that know cooked files do the lookup (the image loader).
    Cooked,
    // Pack entries only (LibraryConfig::packs): a file by its name, a source image by its cooked
    // file's name. No disk reads, no fallback, no hot reload. A packaged game.
    Packed,
};

// Where the library's bookkeeping runs: collecting finished decodes, choosing what to evict,
// checking files for hot reload. GPU uploads and frees stay on the frame thread either way.

enum class Threading : u8 {
    // All of it inside update(). No extra thread: for games with few assets, where a second
    // thread would only wake up to find nothing to do.
    FrameThread,
    // A library thread of its own, asleep until there is work. update() then only uploads and
    // frees GPU objects. For games that stream many assets.
    OwnThread,
};

// Fixed at construction: threading, worker_threads, names, mode. The rest can change with setConfig().
struct LibraryConfig {
        // What a name means on disk: load("textures/wood.png") reads names.source(it). The
        // default: relative to the working directory, as a plain path.
        AssetNames names;
        AssetMode mode = AssetMode::Source;
        // AssetMode::Packed reads only these. Null there (packs_error says why): every load fails.
        std::shared_ptr<const pack::PackSet> packs;
        std::string packs_error;
        Threading threading = Threading::FrameThread;
        u32 worker_threads = 0; // 0 = pick from the core count
        // Per-update() upload allowance. At least one upload always runs. Unset: 0.5 ms while the
        // decode workers write GPU memory themselves (gpu::workerUploads(): update() then only
        // wraps it, ~10 us an asset), 2 ms when update() does the copies.
        std::optional<f32> upload_ms;
        usize upload_bytes = usize{32} << 20;
        // Unreferenced assets stay cached until resident bytes exceed this; 0 = evict at once.
        usize memory_budget = usize{512} << 20;
        // Per-update() eviction allowance: freeing a whole level in one frame is a visible hitch.
        // Both limits apply. The count matters most: every GPU buffer and image is destroyed at
        // sokol's commit whatever its size (~22 us each with GAMEENGINE_VMA=0, NVIDIA; far less
        // with VMA, where most frees return memory to a block).
        usize evict_bytes = usize{64} << 20;
        u32 evict_assets = 64;
        // Workers pause while this much decoded data is waiting to upload.
        usize decoded_budget = usize{256} << 20;
        bool hot_reload = false;
        f32 hot_reload_interval = 0.5f; // seconds between file checks
};

// The project file's `assets:` section (src/engine/config/schema/engine.idl) as a LibraryConfig,
// its directories relative to root (the project file's directory). An unusable cooked-name
// pattern is an error (what's wrong with assets.cooked.name).
std::expected<LibraryConfig, std::string> libraryConfig(const engine::Assets& section, const std::filesystem::path& root);
// The same, read from the project: the usual way.
//   assets::AssetLibrary library(app.frameHooks(), assets::libraryConfig(app.project()));
// A pattern error is added to the project's errors (and logged), and the default naming used.
LibraryConfig libraryConfig(const config::Project& project);

struct LibraryStats {
        usize resident_bytes = 0;
        usize resident_assets = 0;
        usize evictable_bytes = 0; // resident, but in no Scope
        usize loading = 0;
        usize uploading = 0;
        usize failed = 0;
        usize decoded_bytes_waiting = 0;
        usize pending_uploads = 0;
        usize uploads_last_update = 0;
        usize uploaded_bytes_last_update = 0;
        f32 upload_ms_last_update = 0.0f;
        u64 evictions = 0;
        u64 reloads = 0;
};

class AssetLibrary;

namespace detail {

struct SlotRef {
        u32 index = 0;
        u32 generation = 0;
        bool operator==(const SlotRef&) const = default;
};

struct FileStamp {
        std::filesystem::path path;
        std::filesystem::file_time_type time{}; // min() = missing
        std::filesystem::file_time_type pending{};
};

// Type-erased value plus what it counts against the memory budget.
struct Blob {
        std::shared_ptr<void> data;
        usize bytes = 0;
};

template <typename T>
Blob makeBlob(T value) {
    usize bytes = sizeof(T);
    if constexpr (requires { { value.byteSize() } -> std::convertible_to<usize>; }) {
        bytes += value.byteSize();
    }
    return Blob{std::make_shared<T>(std::move(value)), bytes};
}

std::filesystem::file_time_type fileTime(const std::filesystem::path& path);

// Lets a Scope outlive its library safely.
struct Anchor {
        AssetLibrary* library = nullptr;
};

// Per thread: how many asset guards it holds, and whether one of them is an AssetMut. The
// library asserts on these to rule out the ways the per-asset locks could deadlock.
inline thread_local u32 t_asset_guards = 0;
inline thread_local bool t_asset_writing = false;

} // namespace detail

// What get() and tryGet() return: the asset, read-locked. While it exists no getMut() can
// change the asset and update() will not free it, so it is safe on any thread. Keep it for a
// short scope: a getMut() on another thread waits for it, and so does the frame thread's
// update() when this asset was evicted or reloaded meanwhile. Never keep one across this
// thread's update() (asserted) or hand it to another thread. Several at once are fine, the
// same asset twice included.
template <typename T>
class [[nodiscard]] AssetRef {
    public:
        AssetRef() = default;
        AssetRef(AssetRef&& other) noexcept
            : m_asset(std::exchange(other.m_asset, nullptr)), m_lock(std::exchange(other.m_lock, nullptr)) {}
        AssetRef& operator=(AssetRef&& other) noexcept {
            if (this != &other) {
                reset();
                m_asset = std::exchange(other.m_asset, nullptr);
                m_lock = std::exchange(other.m_lock, nullptr);
            }
            return *this;
        }
        AssetRef(const AssetRef&) = delete;
        AssetRef& operator=(const AssetRef&) = delete;
        ~AssetRef() { reset(); }

        const T* get() const { return m_asset; }
        const T* operator->() const { return m_asset; }
        const T& operator*() const { return *m_asset; }
        explicit operator bool() const { return m_asset != nullptr; }
        bool operator==(std::nullptr_t) const { return m_asset == nullptr; }
        // Unlocks early.
        void reset() {
            if (m_lock != nullptr) {
                m_lock->unlockShared();
                detail::t_asset_guards--;
            }
            m_asset = nullptr;
            m_lock = nullptr;
        }

    private:
        friend class AssetLibrary;
        // `lock` is already held shared, or null for a fallback (never freed, never written).
        AssetRef(const T* asset, detail::AccessLock* lock) : m_asset(asset), m_lock(lock) {
            if (m_lock != nullptr) {
                detail::t_asset_guards++;
            }
        }

        const T* m_asset = nullptr;
        detail::AccessLock* m_lock = nullptr;
};

// What getMut() returns: the asset, write-locked. Every reader of it on every thread waits
// until this is gone, so drop it as soon as the edit is made. While it exists this thread may
// take no other asset guard (asserted): read what the edit needs first.
template <typename T>
class [[nodiscard]] AssetMut {
    public:
        AssetMut() = default;
        AssetMut(AssetMut&& other) noexcept
            : m_asset(std::exchange(other.m_asset, nullptr)), m_lock(std::exchange(other.m_lock, nullptr)) {}
        AssetMut& operator=(AssetMut&& other) noexcept {
            if (this != &other) {
                reset();
                m_asset = std::exchange(other.m_asset, nullptr);
                m_lock = std::exchange(other.m_lock, nullptr);
            }
            return *this;
        }
        AssetMut(const AssetMut&) = delete;
        AssetMut& operator=(const AssetMut&) = delete;
        ~AssetMut() { reset(); }

        T* get() const { return m_asset; }
        T* operator->() const { return m_asset; }
        T& operator*() const { return *m_asset; }
        explicit operator bool() const { return m_asset != nullptr; }
        bool operator==(std::nullptr_t) const { return m_asset == nullptr; }
        // Unlocks early.
        void reset() {
            if (m_lock != nullptr) {
                m_lock->unlock();
                detail::t_asset_guards--;
                detail::t_asset_writing = false;
            }
            m_asset = nullptr;
            m_lock = nullptr;
        }

    private:
        friend class AssetLibrary;
        // `lock` is already held exclusively.
        AssetMut(T* asset, detail::AccessLock* lock) : m_asset(asset), m_lock(lock) {
            detail::t_asset_guards++;
            detail::t_asset_writing = true;
        }

        T* m_asset = nullptr;
        detail::AccessLock* m_lock = nullptr;
};

// What a decoder sees. Runs on a worker: no sg_*, no AssetLibrary.
// What AssetMode::Packed reads through: the packs, and the names that map a file to its entry.
struct PackedFiles {
        AssetNames names;
        std::shared_ptr<const pack::PackSet> packs; // null: packs_error
        std::string packs_error;

        // The entry for `file`, a file under names' source root, by its name.
        Result<std::vector<u8>> read(const std::filesystem::path& file) const;
        // The entry for `file`'s cooked file in `variant` ("srgb", "linear"), by the cooked file's
        // name relative to the cooked root.
        Result<std::vector<u8>> readCooked(const std::filesystem::path& file, std::string_view variant) const;
};

class DecodeContext {
    public:
        explicit DecodeContext(AssetPath path, std::shared_ptr<const PackedFiles> packed = nullptr) : m_path(std::move(path)), m_packed(std::move(packed)) {}

        const std::filesystem::path& file() const { return m_path.file; }
        const std::string& label() const { return m_path.label; }

        // Reads a whole file and watches it for hot reload; in packed mode, its pack entry.
        Result<std::vector<u8>> readFile(const std::filesystem::path& path);
        // Watches a file something else (cgltf, ...) is about to read. Nothing in packed mode.
        void watch(const std::filesystem::path& path);
        // Non-null in AssetMode::Packed: a decoder that reads files itself must go through it.
        const PackedFiles* packed() const { return m_packed.get(); }

    private:
        friend class AssetLibrary;

        AssetPath m_path;
        std::shared_ptr<const PackedFiles> m_packed;
        std::vector<detail::FileStamp> m_files;
};

// What an uploader sees. Runs on the frame thread, where sg_* is allowed, without the library's
// lock held. Everything published or loaded here becomes a dependency: resident for as long as
// this asset is.
class UploadContext {
    public:
        const AssetPath& path() const;

        // Adds "<file>#<label>" from data already decoded; uploaded under the same budget.
        template <typename T, typename Cpu>
        AssetHandle<T> publish(std::string label, Cpu cpu);
        // Same, when the finished asset is already in hand: resident at once, no upload.
        template <typename T>
        AssetHandle<T> publishValue(std::string label, T value);
        // Same, for data that still needs a worker (an embedded PNG).
        template <typename T, typename Cpu>
        AssetHandle<T> publishJob(std::string label, std::function<Result<Cpu>()> decode);
        template <typename T>
        AssetHandle<T> load(const AssetPath& path);

    private:
        friend class AssetLibrary;

        UploadContext(AssetLibrary& library, u32 self) : m_library(library), m_self(self) {}

        AssetLibrary& m_library;
        u32 m_self;
        std::vector<u32> m_dependencies;
        std::vector<u32> m_published;
        // Retained while the uploader runs: it runs without the lock, and another thread's
        // eviction must not take what it just published before this asset is installed.
        std::vector<u32> m_held;
        void hold(u32 index);
};

// Keeps a set of assets resident: a level, a world cell, a menu. Destroying it makes them
// evictable (and cancels what had not loaded yet). Any thread, but one Scope is used by one
// thread at a time (like a std::vector); wait() is frame thread only.
class Scope {
    public:
        struct Progress {
                usize done = 0; // Ready or Failed
                usize failed = 0;
                usize total = 0;
                f32 fraction() const { return total == 0 ? 1.0f : static_cast<f32>(done) / static_cast<f32>(total); }
                bool complete() const { return done == total; }
        };

        Scope() = default;
        ~Scope() { release(); }
        Scope(Scope&& other) noexcept : m_anchor(std::move(other.m_anchor)), m_pins(std::move(other.m_pins)) { other.m_pins.clear(); }
        Scope& operator=(Scope&& other) noexcept;

        template <typename T>
        AssetHandle<T> load(const AssetPath& path, i32 priority = priority::Normal);
        // Takes ownership of a value built in code (a procedural mesh).
        template <typename T>
        AssetHandle<T> add(T value);
        template <typename T>
        void retain(AssetHandle<T> handle);

        // Counts everything the scope's assets depend on too; the total grows as files open.
        Progress progress() const;
        // Blocks until complete, with no upload budget. For loading screens and tools.
        void wait();
        void release();

    private:
        friend class AssetLibrary;

        explicit Scope(std::shared_ptr<detail::Anchor> anchor) : m_anchor(std::move(anchor)) {}

        std::shared_ptr<detail::Anchor> m_anchor;
        std::vector<detail::SlotRef> m_pins;
};

// Every asset, by (type, file, label). Two-stage loading: decode on a worker, upload on the
// frame thread. See src/engine/docs/assets/asset_library.html.
//
// Threads: load, add, retain, release, setPriority, reload, state, error, version, stats and
// config are safe from any thread, and so are get/tryGet/getMut, each behind the asset's own
// read/write lock (AssetRef, AssetMut). update, waitAll, Scope::wait and clear call sg_* and
// run on the frame thread only, holding no asset guard. Register types and fallbacks before other
// threads start loading.
class AssetLibrary {
    public:
        // Manual: call update() yourself once per frame (tools, tests, custom loops).
        explicit AssetLibrary(LibraryConfig config = {});
        // Automatic: registers update() with `hooks` (app::Context::frameHooks()), so it runs at
        // the start of every frame before the State's frame(), until this library is destroyed.
        // `hooks` must outlive the library (Context outlives the State).
        explicit AssetLibrary(utils::FrameHooks& hooks, LibraryConfig config = {});
        ~AssetLibrary();

        AssetLibrary(const AssetLibrary&) = delete;
        AssetLibrary& operator=(const AssetLibrary&) = delete;

        // --- Registration. Extensions are lower-case with the dot; "*" matches any.
        template <typename T, typename Cpu = T>
        void setDecoder(std::initializer_list<std::string> extensions, std::type_identity_t<std::function<Result<Cpu>(DecodeContext&)>> decode);
        // Not needed when Cpu is T: the decoded value is the asset.
        template <typename T, typename Cpu>
        void setUploader(std::type_identity_t<std::function<Result<T>(UploadContext&, Cpu&&)>> upload);
        // Labelled T's in these files come from loading the whole file as a Container.
        template <typename T, typename Container>
        void setContainer(std::initializer_list<std::string> extensions);
        // What get() returns while loading, and after a failure.
        template <typename T>
        void setFallbacks(std::optional<T> loading, std::optional<T> error);

        // --- Loading. Never blocks, never fails here: the handle is valid straight away.
        // Pinned until clear(); use a Scope for anything shorter-lived.
        template <typename T>
        AssetHandle<T> load(const AssetPath& path, i32 priority = priority::Normal) {
            return m_root.load<T>(path, priority);
        }
        template <typename T>
        AssetHandle<T> add(T value) {
            return m_root.add<T>(std::move(value));
        }
        Scope createScope() { return Scope(m_anchor); }

        // --- Access. Any thread. Each asset has its own read/write lock: get() and tryGet()
        // take it shared (readers never wait on each other, only on a getMut() of the same
        // asset), getMut() takes it exclusively. The guard holds the lock; keep the handle,
        // not the guard, across frames.
        // The asset, else its type's fallback, else empty (also for null/stale handles).
        template <typename T>
        AssetRef<T> get(AssetHandle<T> handle) const;
        // The asset itself or empty; never a fallback.
        template <typename T>
        AssetRef<T> tryGet(AssetHandle<T> handle) const;
        // The asset for writing, or empty if it isn't resident. Waits for every reader of
        // this asset to let go. Edits are seen by every holder, and lost if the asset reloads
        // or is evicted; version() does not change. A GPU asset's struct can be edited, but
        // any sg_* still belongs on the frame thread. Logged at LL_DEBUG.
        template <typename T>
        AssetMut<T> getMut(AssetHandle<T> handle);

        template <typename T>
        AssetState state(AssetHandle<T> handle) const {
            const Slot* slot = live(handle.index, handle.generation);
            const AssetState state = slot != nullptr ? slot->state.load(std::memory_order_acquire) : AssetState::Unloaded;
            return slot != nullptr && slot->generation.load(std::memory_order_acquire) == handle.generation ? state : AssetState::Unloaded;
        }
        // The last load error, also after a reload that kept the previous version.
        template <typename T>
        std::string error(AssetHandle<T> handle) const {
            std::lock_guard lock(m_mutex);
            const Slot* slot = find(handle.index, handle.generation);
            return slot != nullptr ? slot->error : std::string{};
        }
        // Goes up every time the payload is replaced; compare to spot a reload.
        template <typename T>
        u32 version(AssetHandle<T> handle) const {
            const Slot* slot = live(handle.index, handle.generation);
            const u32 version = slot != nullptr ? slot->version.load(std::memory_order_acquire) : 0;
            return slot != nullptr && slot->generation.load(std::memory_order_acquire) == handle.generation ? version : 0;
        }
        template <typename T>
        void setPriority(AssetHandle<T> handle, i32 priority);
        // Decodes again; the current version stays in use until the new one is ready.
        template <typename T>
        void reload(AssetHandle<T> handle);

        // --- Frame thread. Once per frame, before drawing: uploads (and, with
        // Threading::FrameThread, all the bookkeeping too), then frees what was evicted.
        // Built with FrameHooks it runs by itself; call it only with auto update off.
        void update();
        // With FrameHooks: off = the hook skips update() until it is turned on again, and the
        // app calls update() itself. A loading screen doesn't need this -- it wants more
        // update, not less: raise upload_ms with setConfig(), or Scope::wait() to block.
        void setAutoUpdate(bool on) { m_auto_update.store(on, std::memory_order_relaxed); }
        bool autoUpdate() const { return m_frame_hook && m_auto_update.load(std::memory_order_relaxed); }
        // Blocks until nothing is loading and eviction has caught up, with no budgets.
        void waitAll();
        // Drops everything: every handle becomes stale. Call before sg_shutdown(), with no
        // other thread using the library.
        void clear();

        LibraryConfig config() const;
        // threading and worker_threads keep their values from construction.
        void setConfig(const LibraryConfig& config);
        LibraryStats stats() const;

        // How this library names files (LibraryConfig::names; fixed at construction).
        const AssetNames& names() const { return m_names; }
        // LibraryConfig::mode, fixed at construction.
        AssetMode mode() const { return m_mode; }
        // The canonical file a name loads: names().source(name), made absolute and canonical.
        std::filesystem::path resolve(const std::filesystem::path& name) const { return canonical(m_names.source(name)); }

        static std::filesystem::path canonical(const std::filesystem::path& path);

    private:
        friend class Scope;
        friend class UploadContext;

        static constexpr u32 kNone = ~0u;

        using DecodeFn = std::function<Result<detail::Blob>(DecodeContext&)>;
        using Lock = std::unique_lock<std::mutex>;
        using UploadFn = std::function<Result<detail::Blob>(UploadContext&, void*)>;

        struct TypeInfo {
                std::string name;
                std::type_index cpu_type = typeid(void);
                std::unordered_map<std::string, std::shared_ptr<const DecodeFn>> decoders; // by extension
                std::unordered_map<std::string, std::type_index> containers;               // by extension
                UploadFn upload;                                                           // empty = the cpu value is the asset
                std::shared_ptr<void> loading;
                std::shared_ptr<void> error;
        };

        struct Key {
                std::type_index type;
                std::string file;
                std::string label;
                bool operator==(const Key&) const = default;
        };
        struct KeyHash {
                usize operator()(const Key& k) const;
        };

        // The atomics are what get(), state() and version() read without m_mutex; everything
        // else is guarded by m_mutex. A reader checks `generation` before and after, so a slot
        // reused by another thread in between reads as stale rather than as the wrong asset.
        // `access` guards the payload's contents (AssetRef/AssetMut) and keeps freeRetired()
        // from freeing a payload a guard still points at. Never taken while holding m_mutex.
        struct Slot {
                mutable detail::AccessLock access;
                std::atomic<u32> generation{1};
                std::atomic<AssetState> state{AssetState::Unloaded};
                std::atomic<void*> ready{nullptr}; // payload.data.get(), published for get()
                std::atomic<const TypeInfo*> info{nullptr};
                std::atomic<u32> version{0};
                mutable std::atomic<u64> last_used{0};

                std::type_index type = typeid(void);
                AssetPath path;
                bool in_use = false;
                bool runtime = false;   // add()ed: no file to come back from
                bool in_flight = false; // a decode or upload for `epoch` is pending
                u32 refs = 0;           // scopes + dependents
                u64 epoch = 0;          // results from an older epoch are dropped
                i32 priority = 0;
                JobPool::JobId job = 0;
                detail::Blob payload;
                std::vector<u32> dependencies; // each retained once, while resident
                u32 container = kNone;
                std::vector<u32> children; // slots whose container is this one
                std::vector<detail::FileStamp> files;
                std::string error;
        };

        struct Completion {
                detail::SlotRef slot;
                u64 epoch = 0;
                Result<detail::Blob> result;
                std::vector<detail::FileStamp> files;
        };
        // Slots never move once made, so get() can index them while another thread adds more.
        class SlotTable {
            public:
                static constexpr u32 kChunkBits = 10;
                static constexpr u32 kChunkSize = 1u << kChunkBits;
                static constexpr u32 kMaxChunks = 4096; // 4M slots

                SlotTable() = default;
                ~SlotTable();
                SlotTable(const SlotTable&) = delete;
                SlotTable& operator=(const SlotTable&) = delete;

                u32 size() const { return m_size.load(std::memory_order_acquire); }
                Slot& operator[](u32 index) { return m_chunks[index >> kChunkBits].load(std::memory_order_acquire)[index & (kChunkSize - 1)]; }
                const Slot& operator[](u32 index) const { return const_cast<SlotTable&>(*this)[index]; }
                // Under the library's lock.
                u32 grow();

            private:
                std::array<std::atomic<Slot*>, kMaxChunks> m_chunks{};
                std::atomic<u32> m_size{0};
        };

        // Outlives the library inside running jobs. Also how the library thread sleeps: on
        // `arrived`, until a decode finishes, a poll is done, or update() asks it to evict.
        struct Inbox {
                std::mutex mutex;
                std::condition_variable arrived;
                std::vector<Completion> completions;
                std::vector<detail::FileStamp> polled;
                bool poll_done = false;
                bool wake = false; // update(): a frame passed with eviction to do
                bool stop = false;
                u64 drained = 0; // bumped after the library thread drains: pumpUntil waits on it
        };
        struct PendingUpload {
                detail::SlotRef slot;
                u64 epoch = 0;
                detail::Blob cpu;
        };

        template <typename T>
        TypeInfo& info();
        template <typename T, typename Cpu>
        void bindCpuType();
        static std::string demangle(const char* mangled);

        const Slot* find(u32 index, u32 generation) const;
        // Lock-free: the slot if its generation matched when read (check again after reading).
        const Slot* live(u32 index, u32 generation) const;
        // "<path> (<type>)", for logs. Takes m_mutex.
        std::string describe(u32 index, u32 generation) const;
        u32 findOrCreate(std::type_index type, const AssetPath& canonical_path, i32 priority);
        u32 allocateSlot();
        u32 loadSlot(std::type_index type, const AssetPath& path, i32 priority);
        u32 addSlot(std::type_index type, detail::Blob payload);
        // The slot, plus its container when it has one.
        void pin(u32 index, std::vector<detail::SlotRef>& pins);
        void unpin(std::vector<detail::SlotRef>& pins);

        void retain(u32 index);
        void release(u32 index);
        void startLoad(u32 index);
        void startJob(u32 index, std::shared_ptr<const DecodeFn> decode);
        void restart(u32 index);
        void cancelLoad(u32 index);
        void fail(u32 index, std::string message);
        void linkContainer(u32 child, u32 container);
        void applyPriority(u32 index, i32 priority);
        void queueUpload(u32 index, detail::Blob cpu);
        u32 publishSlot(u32 container, std::type_index type, std::string label);
        void applyUpload(Lock& lock, PendingUpload upload);
        void install(u32 index, detail::Blob payload, std::vector<u32> dependencies);
        void setPayload(Slot& slot, detail::Blob payload);
        void dropPayload(Slot& slot);
        void evict(u32 index);
        void resetSlot(Slot& slot);

        void drainInbox();
        // Drain, evict, poll: update()'s work on FrameThread, the library thread's on OwnThread.
        void housekeeping(bool unlimited);
        // Releases the lock around each uploader.
        void runUploads(Lock& lock, bool unlimited);
        void evictOverBudget(bool unlimited);
        void pollFiles();
        bool idle() const;
        // Everything without budgets until done() (called with the lock held), sleeping on the
        // inbox in between.
        void pumpUntil(const std::function<bool()>& done);
        Scope::Progress progress(std::span<const detail::SlotRef> roots) const;
        void threadLoop();
        void freeRetired(); // frame thread, without the lock

        mutable std::mutex m_mutex; // everything below that is not atomic
        LibraryConfig m_config;
        const AssetNames m_names; // m_config.names, never written again: read without the lock
        const AssetMode m_mode;
        const std::shared_ptr<const PackedFiles> m_packed; // AssetMode::Packed only
        std::unordered_map<std::type_index, TypeInfo> m_types;
        SlotTable m_slots;
        std::vector<u32> m_free;
        std::unordered_map<Key, u32, KeyHash> m_by_key;

        std::deque<PendingUpload> m_uploads;
        // Payloads dropped since the last update(): freed there, on the frame thread, because
        // they may hold GPU objects and a get() this frame may still point at them.
        // A payload no longer in its slot, freed by freeRetired() once `access` (its slot's
        // lock, null if it was never published) shows no guard still points at it.
        struct Retired {
                std::shared_ptr<void> data;
                detail::AccessLock* access = nullptr;
        };
        std::vector<Retired> m_retired;
        usize m_decoded_bytes = 0;
        usize m_resident_bytes = 0;
        std::atomic<u64> m_frame{0};
        u64 m_evicted_frame = ~u64{0}; // OwnThread: eviction runs once per frame
        bool m_evict_dirty = false;    // something became evictable, or memory grew, since the last full pass
        bool m_poll_running = false;
        f64 m_last_poll = 0.0;
        LibraryStats m_stats;

        std::shared_ptr<Inbox> m_inbox;
        std::shared_ptr<detail::Anchor> m_anchor;
        Scope m_root;
        std::unique_ptr<JobPool> m_pool;
        std::thread m_thread; // OwnThread; stopped and joined first, then the pool

        // Set by the FrameHooks constructor; reset first in ~AssetLibrary.
        utils::FrameHooks::Handle m_frame_hook;
        std::atomic<bool> m_auto_update{true};
};

// --- Templates -----------------------------------------------------------------------------

template <typename T>
AssetLibrary::TypeInfo& AssetLibrary::info() {
    TypeInfo& type = m_types[typeid(T)];
    if (type.name.empty()) {
        type.name = demangle(typeid(T).name());
    }
    return type;
}

template <typename T, typename Cpu>
void AssetLibrary::bindCpuType() {
    TypeInfo& type = info<T>();
    if (type.cpu_type != typeid(void) && type.cpu_type != typeid(Cpu)) {
        RLOG(LL_FATAL, "assets: %s is already registered with a different decoded type", type.name.c_str());
    }
    type.cpu_type = typeid(Cpu);
}

template <typename T, typename Cpu>
void AssetLibrary::setDecoder(std::initializer_list<std::string> extensions, std::type_identity_t<std::function<Result<Cpu>(DecodeContext&)>> decode) {
    std::lock_guard lock(m_mutex);
    bindCpuType<T, Cpu>();
    auto erased = std::make_shared<const DecodeFn>([decode = std::move(decode)](DecodeContext& context) -> Result<detail::Blob> {
        return decode(context).transform([](Cpu&& cpu) { return detail::makeBlob<Cpu>(std::move(cpu)); });
    });
    for (const std::string& extension : extensions) {
        info<T>().decoders[extension] = erased;
    }
}

template <typename T, typename Cpu>
void AssetLibrary::setUploader(std::type_identity_t<std::function<Result<T>(UploadContext&, Cpu&&)>> upload) {
    std::lock_guard lock(m_mutex);
    bindCpuType<T, Cpu>();
    info<T>().upload = [upload = std::move(upload)](UploadContext& context, void* cpu) -> Result<detail::Blob> {
        return upload(context, std::move(*static_cast<Cpu*>(cpu))).transform([](T&& value) { return detail::makeBlob<T>(std::move(value)); });
    };
}

template <typename T, typename Container>
void AssetLibrary::setContainer(std::initializer_list<std::string> extensions) {
    std::lock_guard lock(m_mutex);
    info<Container>();
    for (const std::string& extension : extensions) {
        info<T>().containers.insert_or_assign(extension, std::type_index(typeid(Container)));
    }
}

template <typename T>
void AssetLibrary::setFallbacks(std::optional<T> loading, std::optional<T> error) {
    std::lock_guard lock(m_mutex);
    TypeInfo& type = info<T>();
    type.loading = loading ? std::make_shared<T>(std::move(*loading)) : nullptr;
    type.error = error ? std::make_shared<T>(std::move(*error)) : nullptr;
}

template <typename T>
AssetRef<T> AssetLibrary::tryGet(AssetHandle<T> handle) const {
    const Slot* slot = live(handle.index, handle.generation);
    if (slot == nullptr) {
        return {};
    }
    assert(!detail::t_asset_writing && "assets: get() while this thread holds an AssetMut (would deadlock)");
    slot->access.lockShared();
    void* asset = slot->ready.load(std::memory_order_acquire);
    if (asset == nullptr || slot->generation.load(std::memory_order_acquire) != handle.generation) {
        slot->access.unlockShared();
        return {};
    }
    slot->last_used.store(m_frame.load(std::memory_order_relaxed), std::memory_order_relaxed);
    return AssetRef<T>(static_cast<const T*>(asset), &slot->access);
}

template <typename T>
AssetRef<T> AssetLibrary::get(AssetHandle<T> handle) const {
    if (AssetRef<T> asset = tryGet(handle)) {
        return asset;
    }
    const Slot* slot = live(handle.index, handle.generation);
    if (slot == nullptr) {
        return {};
    }
    const TypeInfo* type = slot->info.load(std::memory_order_acquire);
    const AssetState state = slot->state.load(std::memory_order_acquire);
    if (type == nullptr || slot->generation.load(std::memory_order_acquire) != handle.generation) {
        return {};
    }
    const bool failed = state == AssetState::Failed && type->error != nullptr;
    return AssetRef<T>(static_cast<const T*>((failed ? type->error : type->loading).get()), nullptr);
}

template <typename T>
AssetMut<T> AssetLibrary::getMut(AssetHandle<T> handle) {
    Slot* slot = const_cast<Slot*>(live(handle.index, handle.generation));
    if (slot == nullptr) {
        RLOG(LL_DEBUG, "assets: getMut: stale or null handle");
        return {};
    }
    assert(detail::t_asset_guards == 0 && "assets: getMut() while this thread holds another asset guard (could deadlock)");
    slot->access.lock();
    void* asset = slot->ready.load(std::memory_order_acquire);
    if (asset == nullptr || slot->generation.load(std::memory_order_acquire) != handle.generation) {
        slot->access.unlock();
        RLOG(LL_DEBUG, "assets: getMut %s: not resident", describe(handle.index, handle.generation).c_str());
        return {};
    }
    RLOG(LL_DEBUG, "assets: getMut %s: writable", describe(handle.index, handle.generation).c_str());
    return AssetMut<T>(static_cast<T*>(asset), &slot->access);
}

template <typename T>
void AssetLibrary::setPriority(AssetHandle<T> handle, i32 priority) {
    std::lock_guard lock(m_mutex);
    if (find(handle.index, handle.generation) != nullptr) {
        applyPriority(handle.index, priority);
    }
}

template <typename T>
void AssetLibrary::reload(AssetHandle<T> handle) {
    std::lock_guard lock(m_mutex);
    if (find(handle.index, handle.generation) != nullptr) {
        restart(handle.index);
    }
}

template <typename T>
AssetHandle<T> Scope::load(const AssetPath& path, i32 priority) {
    if (m_anchor == nullptr || m_anchor->library == nullptr) {
        return {};
    }
    AssetLibrary& library = *m_anchor->library;
    // Resolving the path touches the file system: done before taking the lock.
    const AssetPath full{library.resolve(path.file), path.label};
    std::lock_guard lock(library.m_mutex);
    library.info<T>();
    const u32 index = library.loadSlot(typeid(T), full, priority);
    library.pin(index, m_pins);
    return {index, library.m_slots[index].generation};
}

template <typename T>
AssetHandle<T> Scope::add(T value) {
    if (m_anchor == nullptr || m_anchor->library == nullptr) {
        return {};
    }
    AssetLibrary& library = *m_anchor->library;
    detail::Blob blob = detail::makeBlob<T>(std::move(value));
    std::lock_guard lock(library.m_mutex);
    library.info<T>();
    const u32 index = library.addSlot(typeid(T), std::move(blob));
    library.pin(index, m_pins);
    return {index, library.m_slots[index].generation};
}

template <typename T>
void Scope::retain(AssetHandle<T> handle) {
    if (m_anchor == nullptr || m_anchor->library == nullptr) {
        return;
    }
    AssetLibrary& library = *m_anchor->library;
    std::lock_guard lock(library.m_mutex);
    if (library.find(handle.index, handle.generation) != nullptr) {
        library.pin(handle.index, m_pins);
    }
}

template <typename T, typename Cpu>
AssetHandle<T> UploadContext::publish(std::string label, Cpu cpu) {
    std::lock_guard lock(m_library.m_mutex);
    if constexpr (std::same_as<T, Cpu>) {
        m_library.bindCpuType<T, T>();
    } else if (m_library.info<T>().cpu_type != typeid(Cpu)) {
        RLOG(LL_FATAL, "assets: publish<%s>: no uploader takes that decoded type", m_library.info<T>().name.c_str());
    }
    const u32 index = m_library.publishSlot(m_self, typeid(T), std::move(label));
    m_published.push_back(index);
    m_dependencies.push_back(index);
    m_library.queueUpload(index, detail::makeBlob<Cpu>(std::move(cpu)));
    hold(index);
    return {index, m_library.m_slots[index].generation};
}

template <typename T>
AssetHandle<T> UploadContext::publishValue(std::string label, T value) {
    detail::Blob blob = detail::makeBlob<T>(std::move(value));
    std::lock_guard lock(m_library.m_mutex);
    m_library.info<T>();
    const u32 index = m_library.publishSlot(m_self, typeid(T), std::move(label));
    m_published.push_back(index);
    m_dependencies.push_back(index);
    m_library.install(index, std::move(blob), {});
    hold(index);
    return {index, m_library.m_slots[index].generation};
}

template <typename T, typename Cpu>
AssetHandle<T> UploadContext::publishJob(std::string label, std::function<Result<Cpu>()> decode) {
    std::lock_guard lock(m_library.m_mutex);
    if (m_library.info<T>().cpu_type != typeid(Cpu)) {
        RLOG(LL_FATAL, "assets: publishJob<%s>: no uploader takes that decoded type", m_library.info<T>().name.c_str());
    }
    const u32 index = m_library.publishSlot(m_self, typeid(T), std::move(label));
    m_published.push_back(index);
    m_dependencies.push_back(index);
    m_library.startJob(index, std::make_shared<const AssetLibrary::DecodeFn>([decode = std::move(decode)](DecodeContext&) -> Result<detail::Blob> {
        return decode().transform([](Cpu&& value) { return detail::makeBlob<Cpu>(std::move(value)); });
    }));
    hold(index);
    return {index, m_library.m_slots[index].generation};
}

template <typename T>
AssetHandle<T> UploadContext::load(const AssetPath& path) {
    const AssetPath full{m_library.resolve(path.file), path.label};
    std::lock_guard lock(m_library.m_mutex);
    m_library.info<T>();
    const u32 index = m_library.loadSlot(typeid(T), full, m_library.m_slots[m_self].priority);
    m_dependencies.push_back(index);
    if (m_library.m_slots[index].container != AssetLibrary::kNone) {
        m_dependencies.push_back(m_library.m_slots[index].container);
        hold(m_library.m_slots[index].container); // container first, as pin() does
    }
    hold(index);
    return {index, m_library.m_slots[index].generation};
}

} // namespace assets
