#include <engine/assets/asset_library.hpp>

#include <engine/gpu/handle.hpp>
#include <engine/config/project.hpp>
#include <idl/engine.hpp>

#include <cxxabi.h>

#include <chrono>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <limits>
#include <thread>
#include <unordered_set>

namespace assets {

std::expected<LibraryConfig, std::string> libraryConfig(const engine::Assets& section, const std::filesystem::path& root) {
    constexpr usize mib = usize{1} << 20;
    auto names = AssetNames::fromSection(section, root);
    if (!names) {
        return std::unexpected(names.error()); // about assets.cooked.name, the only part that can fail
    }
    LibraryConfig out;
    out.names = std::move(*names);
    out.mode = section.mode == engine::AssetMode::cooked ? AssetMode::Cooked : section.mode == engine::AssetMode::packed ? AssetMode::Packed : AssetMode::Source;
    if (out.mode == AssetMode::Packed) {
        std::error_code error;
        const std::filesystem::path dir = std::filesystem::absolute(root / section.packs, error).lexically_normal();
        auto packs = pack::PackSet::openDirectory(dir);
        if (packs) {
            out.packs = std::make_shared<const pack::PackSet>(std::move(*packs));
        } else {
            out.packs_error = packs.error();
        }
    }
    out.threading = section.threading == engine::AssetThreading::own_thread ? Threading::OwnThread : Threading::FrameThread;
    out.worker_threads = section.worker_threads;
    out.upload_ms = section.upload_ms;
    out.upload_bytes = usize{section.upload_mb} * mib;
    out.memory_budget = usize{section.memory_budget_mb} * mib;
    out.evict_bytes = usize{section.evict_mb} * mib;
    out.evict_assets = section.evict_assets;
    out.decoded_budget = usize{section.decoded_budget_mb} * mib;
    out.hot_reload = section.hot_reload;
    out.hot_reload_interval = section.hot_reload_interval;
    return out;
}

LibraryConfig libraryConfig(const config::Project& project) {
    const auto checked = [&](LibraryConfig config) {
        if (!config.packs_error.empty()) {
            project.report("assets.packs", config.packs_error);
        }
        for (const std::string& name : config.packs ? config.packs->duplicates() : std::vector<std::string>{}) {
            project.report("assets.packs", "`" + name + "` is in two packs; the first (by file name) is read");
        }
        return config;
    };
    const engine::Assets section = project.section<engine::Assets>("assets");
    auto config = libraryConfig(section, project.root());
    if (config) {
        return checked(std::move(*config));
    }
    project.report("assets.cooked.name", config.error());
    engine::Assets fallback = section;
    fallback.cooked.name = engine::CookedFiles{}.name;
    return checked(*libraryConfig(fallback, project.root()));
}

namespace {

constexpr usize kMaxWorkers = 8;

f64 secondsNow() {
    return std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Leaves a core each for the frame thread and the driver.
u32 pickWorkerCount(u32 requested) {
    if (requested > 0) {
        return requested;
    }
    const u32 cores = std::thread::hardware_concurrency();
    return static_cast<u32>(std::clamp<usize>(cores > 2 ? cores - 2 : 1, 1, kMaxWorkers));
}

std::string extensionOf(const std::filesystem::path& file) {
    std::string extension = file.extension().string();
    for (char& c : extension) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return extension;
}

template <typename Map>
auto findByExtension(const Map& map, const std::filesystem::path& file) {
    const auto it = map.find(extensionOf(file));
    return it != map.end() ? it : map.find("*");
}

} // namespace

namespace detail {

std::filesystem::file_time_type fileTime(const std::filesystem::path& path) {
    std::error_code error;
    const auto time = std::filesystem::last_write_time(path, error);
    return error ? std::filesystem::file_time_type::min() : time;
}

} // namespace detail

// --- DecodeContext ---------------------------------------------------------------------------

Result<std::vector<u8>> PackedFiles::read(const std::filesystem::path& file) const {
    if (!packs) {
        return std::unexpected("no packs: " + packs_error);
    }
    const auto name = names.name(file);
    if (!name) {
        return std::unexpected(file.string() + " is outside assets.source; packed mode reads only asset names");
    }
    return packs->read(name->generic_string());
}

Result<std::vector<u8>> PackedFiles::readCooked(const std::filesystem::path& file, std::string_view variant) const {
    if (!packs) {
        return std::unexpected("no packs: " + packs_error);
    }
    const auto name = names.name(file);
    const auto cooked = name ? names.cooked(*name, variant) : std::nullopt;
    if (!cooked) {
        return std::unexpected(file.string() + " is outside assets.source; packed mode reads only asset names");
    }
    return packs->read(cooked->lexically_relative(names.layout().cooked_root).generic_string());
}

void DecodeContext::watch(const std::filesystem::path& path) {
    if (m_packed) {
        return; // nothing on disk to watch
    }
    // Stamped before the read: a write that lands during it still counts as a change.
    const auto time = detail::fileTime(path);
    m_files.push_back(detail::FileStamp{path, time, time});
}

Result<std::vector<u8>> DecodeContext::readFile(const std::filesystem::path& path) {
    if (m_packed) {
        return m_packed->read(path);
    }
    watch(path);
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return std::unexpected("cannot open " + path.string());
    }
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        return std::unexpected("cannot open " + path.string());
    }
    std::vector<u8> bytes(static_cast<usize>(file.tellg()));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        return std::unexpected("cannot read " + path.string());
    }
    return bytes;
}

const AssetPath& UploadContext::path() const {
    return m_library.m_slots[m_self].path;
}

// Under the library's lock.
void UploadContext::hold(u32 index) {
    m_library.retain(index);
    m_held.push_back(index);
}

// --- Scope -----------------------------------------------------------------------------------

Scope& Scope::operator=(Scope&& other) noexcept {
    if (this != &other) {
        release();
        m_anchor = std::move(other.m_anchor);
        m_pins = std::move(other.m_pins);
        other.m_pins.clear();
    }
    return *this;
}

void Scope::release() {
    if (m_anchor != nullptr && m_anchor->library != nullptr) {
        std::lock_guard lock(m_anchor->library->m_mutex);
        m_anchor->library->unpin(m_pins);
    }
    m_pins.clear();
}

Scope::Progress Scope::progress() const {
    if (m_anchor == nullptr || m_anchor->library == nullptr) {
        return {};
    }
    std::lock_guard lock(m_anchor->library->m_mutex);
    return m_anchor->library->progress(m_pins);
}

void Scope::wait() {
    if (m_anchor != nullptr && m_anchor->library != nullptr) {
        AssetLibrary& library = *m_anchor->library;
        library.pumpUntil([this, &library] { return library.progress(m_pins).complete(); });
    }
}

// --- Construction, lookup --------------------------------------------------------------------

AssetLibrary::AssetLibrary(LibraryConfig config)
    : m_config(config), m_names(config.names), m_mode(config.mode),
      m_packed(config.mode == AssetMode::Packed ? std::make_shared<const PackedFiles>(PackedFiles{config.names, config.packs, config.packs_error}) : nullptr), m_inbox(std::make_shared<Inbox>()), m_anchor(std::make_shared<detail::Anchor>(this)), m_root(m_anchor),
      m_pool(std::make_unique<JobPool>(pickWorkerCount(config.worker_threads))) {
    if (m_config.threading == Threading::OwnThread) {
        m_thread = std::thread([this] { threadLoop(); });
    }
}

AssetLibrary::AssetLibrary(utils::FrameHooks& hooks, LibraryConfig config) : AssetLibrary(config) {
    m_frame_hook = hooks.add([this] {
        if (m_auto_update.load(std::memory_order_relaxed)) {
            update();
        }
    });
}

AssetLibrary::~AssetLibrary() {
    m_frame_hook.reset(); // no update() from the hook into a half-destroyed library
    if (m_thread.joinable()) {
        {
            std::lock_guard lock(m_inbox->mutex);
            m_inbox->stop = true;
        }
        m_inbox->arrived.notify_all();
        m_thread.join();
    }
    m_pool.reset();
    m_anchor->library = nullptr; // surviving Scopes become inert
}

AssetLibrary::SlotTable::~SlotTable() {
    for (std::atomic<Slot*>& chunk : m_chunks) {
        delete[] chunk.load();
    }
}

u32 AssetLibrary::SlotTable::grow() {
    const u32 index = m_size.load(std::memory_order_relaxed);
    if ((index >> kChunkBits) >= kMaxChunks) {
        RLOG(LL_FATAL, "assets: more than %u assets", kMaxChunks * kChunkSize);
    }
    std::atomic<Slot*>& chunk = m_chunks[index >> kChunkBits];
    if (chunk.load(std::memory_order_relaxed) == nullptr) {
        chunk.store(new Slot[kChunkSize], std::memory_order_release);
    }
    m_size.store(index + 1, std::memory_order_release);
    return index;
}

LibraryConfig AssetLibrary::config() const {
    std::lock_guard lock(m_mutex);
    return m_config;
}

void AssetLibrary::setConfig(const LibraryConfig& config) {
    std::lock_guard lock(m_mutex);
    const LibraryConfig fixed = m_config;
    m_config = config;
    m_config.threading = fixed.threading;
    m_config.worker_threads = fixed.worker_threads;
    m_config.names = fixed.names;
    m_config.mode = fixed.mode;
    m_evict_dirty = true; // the budget may have shrunk
    if (m_thread.joinable()) { // and hot reload may have been switched on
        std::lock_guard inbox(m_inbox->mutex);
        m_inbox->wake = true;
        m_inbox->arrived.notify_all();
    }
}

usize AssetLibrary::KeyHash::operator()(const Key& k) const {
    usize hash = std::hash<std::type_index>{}(k.type);
    hash = hash * 31u + std::hash<std::string>{}(k.file);
    return hash * 31u + std::hash<std::string>{}(k.label);
}

std::string AssetLibrary::demangle(const char* mangled) {
    int status = 0;
    char* out = abi::__cxa_demangle(mangled, nullptr, nullptr, &status);
    std::string name = (status == 0 && out != nullptr) ? out : mangled;
    std::free(out);
    return name;
}

std::filesystem::path AssetLibrary::canonical(const std::filesystem::path& path) {
    std::error_code error;
    const std::filesystem::path absolute = std::filesystem::absolute(path, error);
    std::filesystem::path result = std::filesystem::weakly_canonical(absolute, error);
    return error ? absolute.lexically_normal() : result;
}

const AssetLibrary::Slot* AssetLibrary::find(u32 index, u32 generation) const {
    if (index >= m_slots.size()) {
        return nullptr;
    }
    const Slot& slot = m_slots[index];
    return slot.in_use && slot.generation == generation ? &slot : nullptr;
}

const AssetLibrary::Slot* AssetLibrary::live(u32 index, u32 generation) const {
    if (index >= m_slots.size()) {
        return nullptr;
    }
    const Slot& slot = m_slots[index];
    return slot.generation.load(std::memory_order_acquire) == generation ? &slot : nullptr;
}

std::string AssetLibrary::describe(u32 index, u32 generation) const {
    std::lock_guard lock(m_mutex);
    const Slot* slot = find(index, generation);
    if (slot == nullptr) {
        return "(stale handle)";
    }
    const TypeInfo* type = slot->info.load(std::memory_order_acquire);
    return slot->path.display() + " (" + (type != nullptr ? type->name : std::string("?")) + ")";
}

u32 AssetLibrary::allocateSlot() {
    u32 index = 0;
    if (!m_free.empty()) {
        index = m_free.back();
        m_free.pop_back();
    } else {
        index = m_slots.grow();
    }
    m_slots[index].in_use = true;
    return index;
}

u32 AssetLibrary::findOrCreate(std::type_index type, const AssetPath& canonical_path, i32 priority) {
    const Key key{type, canonical_path.file.string(), canonical_path.label};
    if (const auto it = m_by_key.find(key); it != m_by_key.end()) {
        return it->second;
    }
    const u32 index = allocateSlot();
    Slot& slot = m_slots[index];
    slot.type = type;
    slot.info.store(&m_types.at(type), std::memory_order_release);
    slot.path = canonical_path;
    slot.priority = priority;
    m_by_key.emplace(key, index);
    return index;
}

// `full` is already canonical: callers resolve it before taking the lock.
u32 AssetLibrary::loadSlot(std::type_index type, const AssetPath& full, i32 priority) {
    const u32 index = findOrCreate(type, full, priority);
    if (!full.label.empty()) {
        const TypeInfo& type_info = m_types.at(type);
        if (const auto it = findByExtension(type_info.containers, full.file); it != type_info.containers.end()) {
            linkContainer(index, findOrCreate(it->second, AssetPath{full.file}, priority));
        }
    }
    // A second request never makes the first one slower.
    if (priority > m_slots[index].priority) {
        applyPriority(index, priority);
    }
    return index;
}

void AssetLibrary::applyPriority(u32 index, i32 priority) {
    for (; index != kNone; index = m_slots[index].container) {
        m_slots[index].priority = priority;
        m_pool->setPriority(m_slots[index].job, priority);
    }
}

u32 AssetLibrary::addSlot(std::type_index type, detail::Blob payload) {
    const u32 index = allocateSlot();
    Slot& slot = m_slots[index];
    slot.type = type;
    slot.info.store(&m_types.at(type), std::memory_order_release);
    slot.path = AssetPath{std::filesystem::path("<runtime>")};
    slot.runtime = true;
    install(index, std::move(payload), {});
    return index;
}

void AssetLibrary::linkContainer(u32 child, u32 container) {
    if (m_slots[child].container == container) {
        return;
    }
    m_slots[child].container = container;
    m_slots[container].children.push_back(child);
}

// --- References ------------------------------------------------------------------------------

void AssetLibrary::pin(u32 index, std::vector<detail::SlotRef>& pins) {
    // Container first: the child's load waits on it.
    for (const u32 target : {m_slots[index].container, index}) {
        if (target != kNone) {
            retain(target);
            pins.push_back({target, m_slots[target].generation});
        }
    }
}

void AssetLibrary::unpin(std::vector<detail::SlotRef>& pins) {
    // Reverse of pin(): children before containers.
    for (auto it = pins.rbegin(); it != pins.rend(); ++it) {
        if (find(it->index, it->generation) != nullptr) {
            release(it->index);
        }
    }
    pins.clear();
}

void AssetLibrary::retain(u32 index) {
    Slot& slot = m_slots[index];
    slot.refs++;
    slot.last_used = m_frame.load();
    if (slot.state == AssetState::Unloaded) {
        startLoad(index);
    }
}

void AssetLibrary::release(u32 index) {
    Slot& slot = m_slots[index];
    assert(slot.refs > 0);
    slot.refs--;
    if (slot.refs > 0) {
        return;
    }
    slot.last_used = m_frame.load();
    if (slot.payload.data != nullptr) {
        m_evict_dirty = true;
    } else {
        cancelLoad(index);
        slot.state = AssetState::Unloaded; // Failed too: the next retain tries again
        slot.files.clear();
    }
}

// --- Loading ---------------------------------------------------------------------------------

void AssetLibrary::startLoad(u32 index) {
    Slot& slot = m_slots[index];
    const TypeInfo& type = m_types.at(slot.type);

    if (slot.container != kNone) {
        const AssetState container = m_slots[slot.container].state;
        if (container == AssetState::Ready) {
            fail(index, "the file has no \"" + slot.path.label + "\" of type " + type.name);
        } else if (container == AssetState::Failed) {
            fail(index, "its file failed to load");
        } else {
            slot.state = AssetState::Loading; // the container publishes or fails it
        }
        return;
    }

    const auto decoder = findByExtension(type.decoders, slot.path.file);
    if (decoder == type.decoders.end()) {
        fail(index, "no decoder for " + type.name + " in \"" + extensionOf(slot.path.file) + "\" files");
        return;
    }
    startJob(index, decoder->second);
}

void AssetLibrary::startJob(u32 index, std::shared_ptr<const DecodeFn> decode) {
    Slot& slot = m_slots[index];
    slot.in_flight = true;
    if (slot.payload.data == nullptr) {
        slot.state = AssetState::Loading;
    }

    auto run = [inbox = m_inbox, decode = std::move(decode), path = slot.path, ref = detail::SlotRef{index, slot.generation}, epoch = slot.epoch, packed = m_packed] {
        DecodeContext context(path, packed);
        Completion completion{.slot = ref, .epoch = epoch, .result = std::unexpected(std::string{}), .files = {}};
        try {
            completion.result = (*decode)(context);
        } catch (const std::exception& e) {
            completion.result = std::unexpected(std::string(e.what()));
        }
        completion.files = std::move(context.m_files);
        {
            std::lock_guard lock(inbox->mutex);
            inbox->completions.push_back(std::move(completion));
        }
        inbox->arrived.notify_all(); // the library thread, and a frame thread in waitAll()
    };
    slot.job = m_pool->enqueue(slot.priority, std::move(run));
}

void AssetLibrary::cancelLoad(u32 index) {
    Slot& slot = m_slots[index];
    m_pool->cancel(slot.job);
    slot.job = 0;
    slot.epoch++;
    slot.in_flight = false;
}

void AssetLibrary::restart(u32 index) {
    if (m_slots[index].container != kNone) {
        restart(m_slots[index].container);
        return;
    }
    Slot& slot = m_slots[index];
    if (slot.runtime || (slot.payload.data == nullptr && slot.refs == 0)) {
        return;
    }
    cancelLoad(index);
    m_stats.reloads++;
    startLoad(index);
}

void AssetLibrary::fail(u32 index, std::string message) {
    Slot& slot = m_slots[index];
    slot.in_flight = false;
    slot.error = std::move(message);

    const std::string& type = m_types.at(slot.type).name;
    if (slot.payload.data != nullptr) {
        slot.state = AssetState::Ready;
        RLOG(LL_ERROR, "assets: reload of %s (%s) failed, keeping the old version: %s", slot.path.display().c_str(), type.c_str(), slot.error.c_str());
        return;
    }
    slot.state = slot.refs > 0 ? AssetState::Failed : AssetState::Unloaded; // unreferenced: the next retain tries again
    RLOG(LL_ERROR, "assets: %s (%s) failed: %s", slot.path.display().c_str(), type.c_str(), slot.error.c_str());

    for (const u32 child : std::vector<u32>(slot.children)) {
        if (m_slots[child].state == AssetState::Loading && !m_slots[child].in_flight) {
            fail(child, "its file failed to load");
        }
    }
}

// --- Uploads ---------------------------------------------------------------------------------

u32 AssetLibrary::publishSlot(u32 container, std::type_index type, std::string label) {
    const AssetPath path{m_slots[container].path.file, std::move(label)};
    const u32 index = findOrCreate(type, path, m_slots[container].priority);
    assert(index != container);
    linkContainer(index, container);
    cancelLoad(index);
    m_slots[index].priority = m_slots[container].priority;
    return index;
}

void AssetLibrary::queueUpload(u32 index, detail::Blob cpu) {
    Slot& slot = m_slots[index];
    slot.in_flight = true;
    if (slot.payload.data == nullptr) {
        slot.state = AssetState::Uploading;
    }
    m_decoded_bytes += cpu.bytes;
    m_uploads.push_back(PendingUpload{{index, slot.generation}, slot.epoch, std::move(cpu)});
}

void AssetLibrary::applyUpload(Lock& lock, PendingUpload upload) {
    m_decoded_bytes -= upload.cpu.bytes;

    const Slot* current = find(upload.slot.index, upload.slot.generation);
    if (current == nullptr || current->epoch != upload.epoch) {
        return; // cancelled or superseded
    }
    const u32 index = upload.slot.index;
    const TypeInfo& type = m_types.at(current->type);

    m_stats.uploads_last_update++;
    m_stats.uploaded_bytes_last_update += upload.cpu.bytes;

    if (!type.upload) {
        install(index, std::move(upload.cpu), {});
        return;
    }

    // The uploader runs without the lock: it is most of the frame thread's time, and other
    // threads can keep making requests meanwhile. The context's calls take the lock themselves.
    UploadContext context(*this, index);
    lock.unlock();
    Result<detail::Blob> result = type.upload(context, upload.cpu.data.get());
    upload.cpu = {};
    lock.lock();
    const auto unhold = [&] { // after install() has retained what it keeps
        for (auto it = context.m_held.rbegin(); it != context.m_held.rend(); ++it) {
            release(*it);
        }
    };
    if (const Slot* still = find(index, upload.slot.generation); still == nullptr || still->epoch != upload.epoch) {
        if (result) {
            m_retired.push_back({std::move(result->data)}); // released or reloaded meanwhile; never published
        }
        unhold();
        return;
    }
    if (!result) {
        fail(index, std::move(result.error()));
        unhold();
        return;
    }
    install(index, std::move(*result), std::move(context.m_dependencies));
    unhold();

    // Children asked for by label, or left over from before a reload, that this file lacks.
    const std::unordered_set<u32> published(context.m_published.begin(), context.m_published.end());
    for (const u32 child : std::vector<u32>(m_slots[index].children)) {
        Slot& slot = m_slots[child];
        const bool waiting = slot.state == AssetState::Loading && !slot.in_flight;
        if (published.contains(child) || (!waiting && slot.payload.data == nullptr)) {
            continue;
        }
        dropPayload(slot);
        fail(child, "the file has no \"" + slot.path.label + "\" of type " + m_types.at(slot.type).name);
    }
}

void AssetLibrary::install(u32 index, detail::Blob payload, std::vector<u32> dependencies) {
    for (const u32 dependency : dependencies) {
        retain(dependency);
    }
    Slot& slot = m_slots[index];
    const std::vector<u32> old = std::move(slot.dependencies);
    m_resident_bytes += payload.bytes;
    m_resident_bytes -= slot.payload.bytes;
    m_evict_dirty = true;

    setPayload(slot, std::move(payload));
    slot.dependencies = std::move(dependencies);
    slot.state = AssetState::Ready;
    slot.in_flight = false;
    slot.error.clear();
    slot.version++;
    slot.last_used = m_frame.load();

    // Retained above before being released here: whatever a reload still uses stays resident.
    for (const u32 dependency : old) {
        release(dependency);
    }
}

void AssetLibrary::setPayload(Slot& slot, detail::Blob payload) {
    if (slot.payload.data != nullptr) {
        m_retired.push_back({std::move(slot.payload.data), &slot.access});
    }
    slot.payload = std::move(payload);
    slot.ready.store(slot.payload.data.get(), std::memory_order_release);
}

void AssetLibrary::dropPayload(Slot& slot) {
    m_resident_bytes -= slot.payload.bytes;
    setPayload(slot, {});
    const std::vector<u32> dependencies = std::move(slot.dependencies);
    slot.dependencies.clear();
    for (auto it = dependencies.rbegin(); it != dependencies.rend(); ++it) {
        release(*it);
    }
}

void AssetLibrary::evict(u32 index) {
    Slot& slot = m_slots[index];
    cancelLoad(index);
    slot.state = AssetState::Unloaded;
    slot.files.clear();
    dropPayload(slot);
    m_stats.evictions++;

    if (slot.runtime) {
        resetSlot(slot);
        m_free.push_back(index);
    }
}

// Frees the slot for reuse: every handle to it goes stale. The payload must be gone already.
void AssetLibrary::resetSlot(Slot& slot) {
    assert(slot.payload.data == nullptr);
    const u32 generation = std::max(slot.generation.load() + 1, 1u);
    slot.ready.store(nullptr, std::memory_order_release);
    slot.state = AssetState::Unloaded;
    slot.generation.store(generation, std::memory_order_release);
    slot.version = 0;
    slot.info = nullptr;
    slot.type = typeid(void);
    slot.path = {};
    slot.in_use = false;
    slot.runtime = false;
    slot.in_flight = false;
    slot.refs = 0;
    slot.epoch = 0;
    slot.priority = 0;
    slot.job = 0;
    slot.dependencies.clear();
    slot.container = kNone;
    slot.children.clear();
    slot.files.clear();
    slot.error.clear();
}

// --- Per frame -------------------------------------------------------------------------------

void AssetLibrary::drainInbox() {
    std::vector<Completion> completions;
    {
        std::lock_guard lock(m_inbox->mutex);
        completions.swap(m_inbox->completions);
    }
    for (Completion& completion : completions) {
        const u32 index = completion.slot.index;
        if (const Slot* slot = find(index, completion.slot.generation); slot == nullptr || slot->epoch != completion.epoch) {
            continue;
        }
        m_slots[index].files = std::move(completion.files);
        m_slots[index].job = 0;
        if (completion.result) {
            queueUpload(index, std::move(*completion.result));
        } else {
            fail(index, std::move(completion.result.error()));
        }
    }
    m_pool->setPaused(m_decoded_bytes > m_config.decoded_budget);
}

void AssetLibrary::runUploads(Lock& lock, bool unlimited) {
    m_stats.uploads_last_update = 0;
    m_stats.uploaded_bytes_last_update = 0;
    std::ranges::stable_sort(m_uploads, [this](const PendingUpload& a, const PendingUpload& b) {
        return m_slots[a.slot.index].priority > m_slots[b.slot.index].priority;
    });

    const f32 budget_ms = m_config.upload_ms.value_or(gpu::workerUploads() ? 0.5f : 2.0f);
    const f64 start = secondsNow();
    const auto elapsedMs = [&] { return static_cast<f32>((secondsNow() - start) * 1000.0); };
    while (!m_uploads.empty()) {
        if (!unlimited && m_stats.uploads_last_update > 0) {
            const bool over_bytes = m_stats.uploaded_bytes_last_update + m_uploads.front().cpu.bytes > m_config.upload_bytes;
            if (over_bytes || elapsedMs() >= budget_ms) {
                break;
            }
        }
        PendingUpload upload = std::move(m_uploads.front());
        m_uploads.pop_front();
        applyUpload(lock, std::move(upload));
    }
    m_stats.upload_ms_last_update = elapsedMs();
    m_pool->setPaused(m_decoded_bytes > m_config.decoded_budget);
}

void AssetLibrary::evictOverBudget(bool unlimited) {
    if (!m_evict_dirty) {
        return; // nothing became evictable and nothing grew since a pass that finished
    }
    usize freed = 0;
    u32 count = 0;
    const auto done = [&] {
        return m_resident_bytes <= m_config.memory_budget || (!unlimited && (freed >= m_config.evict_bytes || count >= m_config.evict_assets));
    };
    bool evicted = true;
    while (evicted && !done()) {
        evicted = false;
        std::vector<std::pair<u64, u32>> candidates; // (last_used, slot)
        for (u32 i = 0; i < m_slots.size(); i++) {
            if (m_slots[i].in_use && m_slots[i].refs == 0 && m_slots[i].payload.data != nullptr) {
                candidates.emplace_back(m_slots[i].last_used, i);
            }
        }
        std::ranges::sort(candidates);
        for (const auto& [last_used, index] : candidates) {
            if (done()) {
                break;
            }
            freed += m_slots[index].payload.bytes;
            count++;
            evict(index);
            evicted = true; // may have released dependencies: look again
        }
    }
    // Stopped by this frame's allowance: carry on next frame.
    m_evict_dirty = m_resident_bytes > m_config.memory_budget && (freed >= m_config.evict_bytes || count >= m_config.evict_assets);
}

void AssetLibrary::pollFiles() {
    if (!m_config.hot_reload) {
        return;
    }

    if (m_poll_running) {
        std::vector<detail::FileStamp> polled;
        {
            std::lock_guard lock(m_inbox->mutex);
            if (!m_inbox->poll_done) {
                return;
            }
            polled.swap(m_inbox->polled);
            m_inbox->poll_done = false;
        }
        m_poll_running = false;

        std::unordered_map<std::string, std::filesystem::file_time_type> times;
        for (const detail::FileStamp& stamp : polled) {
            times.emplace(stamp.path.string(), stamp.time);
        }
        for (u32 i = 0; i < m_slots.size(); i++) {
            Slot& slot = m_slots[i];
            bool changed = false;
            for (detail::FileStamp& stamp : slot.files) {
                const auto it = times.find(stamp.path.string());
                if (it == times.end() || slot.in_flight) {
                    continue;
                }
                // Two polls in a row must agree, so a half-written file isn't picked up.
                changed |= it->second != stamp.time && it->second == stamp.pending;
                stamp.pending = it->second;
            }
            if (changed && slot.in_use) {
                RLOG(LL_INFO, "assets: reloading %s", slot.path.display().c_str());
                restart(i);
            }
        }
        return;
    }

    const f64 now = secondsNow();
    if (now - m_last_poll < m_config.hot_reload_interval) {
        return;
    }
    m_last_poll = now;

    std::vector<detail::FileStamp> stamps;
    std::unordered_set<std::string> seen;
    for (u32 i = 0; i < m_slots.size(); i++) {
        const Slot& slot = m_slots[i];
        for (const detail::FileStamp& stamp : slot.files) {
            if (slot.in_use && seen.insert(stamp.path.string()).second) {
                stamps.push_back(stamp);
            }
        }
    }
    if (stamps.empty()) {
        return;
    }
    m_poll_running = true;
    m_pool->enqueue(priority::Background, [inbox = m_inbox, stamps = std::move(stamps)]() mutable {
        for (detail::FileStamp& stamp : stamps) {
            stamp.time = detail::fileTime(stamp.path);
        }
        {
            std::lock_guard lock(inbox->mutex);
            inbox->polled = std::move(stamps);
            inbox->poll_done = true;
        }
        inbox->arrived.notify_all();
    });
}

void AssetLibrary::housekeeping(bool unlimited) {
    drainInbox();
    // On OwnThread the allowance is per frame, however often the thread wakes.
    const u64 frame = m_frame.load();
    if (unlimited || m_config.threading == Threading::FrameThread || frame != m_evicted_frame) {
        m_evicted_frame = frame;
        evictOverBudget(unlimited);
    }
    pollFiles();
}

void AssetLibrary::update() {
    {
        Lock lock(m_mutex);
        m_frame++;
        if (m_config.threading == Threading::FrameThread) {
            drainInbox();
            runUploads(lock, false);
            evictOverBudget(false);
            pollFiles();
        } else {
            runUploads(lock, false);
            // Wake the library thread only when there is eviction to do: an idle game stays idle.
            if (m_evict_dirty && m_resident_bytes > m_config.memory_budget) {
                std::lock_guard inbox(m_inbox->mutex);
                m_inbox->wake = true;
                m_inbox->arrived.notify_all();
            }
        }
    }
    freeRetired();
}

void AssetLibrary::freeRetired() {
    assert(detail::t_asset_guards == 0 && "assets: update() while this thread holds an asset guard (would deadlock)");
    std::vector<Retired> retired;
    {
        std::lock_guard lock(m_mutex);
        retired.swap(m_retired);
    }
    for (const Retired& payload : retired) {
        if (payload.access != nullptr) {
            // A guard taken before the payload left its slot may still point at it: wait it out.
            // One taken since reads the slot's new payload, so this can't wait forever.
            payload.access->lock();
            payload.access->unlock();
        }
    }
    retired.clear(); // destructors may call sg_*: on the frame thread, outside the lock
}

void AssetLibrary::threadLoop() {
    while (true) {
        bool hot_reload = false;
        f32 interval = 0.0f;
        {
            std::lock_guard lock(m_mutex); // read before sleeping: setConfig() wakes us when it changes
            hot_reload = m_config.hot_reload;
            interval = std::max(m_config.hot_reload_interval, 0.001f);
        }
        {
            std::unique_lock lock(m_inbox->mutex);
            const auto ready = [this] { return m_inbox->stop || m_inbox->wake || !m_inbox->completions.empty() || m_inbox->poll_done; };
            if (hot_reload) {
                m_inbox->arrived.wait_for(lock, std::chrono::duration<f32>(interval), ready);
            } else {
                m_inbox->arrived.wait(lock, ready);
            }
            if (m_inbox->stop) {
                return;
            }
            m_inbox->wake = false;
        }
        {
            std::lock_guard lock(m_mutex);
            housekeeping(false);
        }
        {
            std::lock_guard lock(m_inbox->mutex);
            m_inbox->drained++;
        }
        m_inbox->arrived.notify_all();
    }
}

bool AssetLibrary::idle() const {
    for (u32 i = 0; i < m_slots.size(); i++) {
        const Slot& slot = m_slots[i];
        if (slot.in_use && (slot.in_flight || slot.state == AssetState::Loading || slot.state == AssetState::Uploading)) {
            return false;
        }
    }
    return true;
}

void AssetLibrary::pumpUntil(const std::function<bool()>& done) {
    while (true) {
        u64 drained = 0;
        {
            std::lock_guard lock(m_inbox->mutex);
            drained = m_inbox->drained;
        }
        bool finished = false;
        {
            Lock lock(m_mutex);
            m_frame++;
            drainInbox();
            runUploads(lock, true);
            housekeeping(true);
            finished = done();
        }
        freeRetired();
        if (finished) {
            return;
        }
        // Woken by a finished decode, or by the library thread having drained one first.
        std::unique_lock lock(m_inbox->mutex);
        m_inbox->arrived.wait_for(lock, std::chrono::milliseconds(5), [&] { return !m_inbox->completions.empty() || m_inbox->drained != drained; });
    }
}

void AssetLibrary::waitAll() {
    pumpUntil([this] { return idle(); });
}

void AssetLibrary::clear() {
    assert(detail::t_asset_guards == 0 && "assets: clear() while this thread holds an asset guard");
    std::lock_guard lock(m_mutex);
    for (u32 i = 0; i < m_slots.size(); i++) {
        Slot& slot = m_slots[i];
        if (!slot.in_use) {
            continue;
        }
        m_pool->cancel(slot.job);
        setPayload(slot, {});
        resetSlot(slot);
        m_free.push_back(i);
    }
    m_by_key.clear();
    m_uploads.clear();
    m_decoded_bytes = 0;
    m_resident_bytes = 0;
    m_root.m_pins.clear();
    for (auto& [type, type_info] : m_types) {
        type_info.loading.reset();
        type_info.error.reset();
    }
    m_pool->setPaused(false);
    m_retired.clear(); // frame thread (see the header): GPU objects go now, before sg_shutdown()
}

// --- Reporting -------------------------------------------------------------------------------

Scope::Progress AssetLibrary::progress(std::span<const detail::SlotRef> roots) const {
    Scope::Progress progress;
    std::unordered_set<u32> seen;
    std::vector<u32> stack;
    for (const detail::SlotRef& root : roots) {
        if (find(root.index, root.generation) != nullptr && seen.insert(root.index).second) {
            stack.push_back(root.index);
        }
    }
    while (!stack.empty()) {
        const Slot& slot = m_slots[stack.back()];
        stack.pop_back();
        progress.total++;
        progress.done += slot.state == AssetState::Ready || slot.state == AssetState::Failed;
        progress.failed += slot.state == AssetState::Failed;
        for (const u32 dependency : slot.dependencies) {
            if (seen.insert(dependency).second) {
                stack.push_back(dependency);
            }
        }
    }
    return progress;
}

LibraryStats AssetLibrary::stats() const {
    std::lock_guard lock(m_mutex);
    LibraryStats stats = m_stats;
    stats.resident_bytes = m_resident_bytes;
    stats.decoded_bytes_waiting = m_decoded_bytes;
    stats.pending_uploads = m_uploads.size();
    for (u32 i = 0; i < m_slots.size(); i++) {
        const Slot& slot = m_slots[i];
        if (!slot.in_use) {
            continue;
        }
        stats.resident_assets += slot.payload.data != nullptr;
        stats.evictable_bytes += slot.refs == 0 ? slot.payload.bytes : 0;
        stats.loading += slot.state == AssetState::Loading;
        stats.uploading += slot.state == AssetState::Uploading;
        stats.failed += slot.state == AssetState::Failed;
    }
    return stats;
}

} // namespace assets
