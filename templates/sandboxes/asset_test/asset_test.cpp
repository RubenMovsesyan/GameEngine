#define RLOG_IMPLEMENTATION
#include <rlog.h>

#include <engine/assets/asset_library.hpp>
#include <engine/assets/job_pool.hpp>
#include <engine/assets/ktx2.hpp>
#include <engine/assets/loaders/gltf.hpp>
#include <engine/assets/loaders/image.hpp>
#include <engine/utils/frame_hooks.hpp>

#include <libs/testing/generated_assets.hpp>

#include <atomic>
#include <chrono>
#include <cstring>
#include <ctime>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// Headless checks of assets:: (no window, no GPU): lifetimes, cancellation, budgets, failures,
// hot reload, and the CPU half of the built-in loaders.
//
//   ./run asset_test          exits non-zero if anything fails

namespace {

using namespace assets;
namespace fs = std::filesystem;

std::atomic<int> g_checks{0}; // CHECK runs on test threads too
std::atomic<int> g_failures{0};

#define CHECK(condition)                                                                    \
    do {                                                                                    \
        g_checks++;                                                                         \
        if (!(condition)) {                                                                 \
            g_failures++;                                                                   \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #condition);              \
        }                                                                                   \
    } while (0)

fs::path g_dir; // scratch files for the current run

fs::path write(const std::string& name, const std::string& text) {
    const fs::path path = g_dir / name;
    std::ofstream(path, std::ios::binary) << text;
    return path;
}

std::atomic<int> g_live{0}; // Blobs alive: catches leaks and early frees

// Stands in for a GPU resource.
struct Blob {
        std::string text;
        std::shared_ptr<int> token = std::shared_ptr<int>(new int(0), [](int* p) {
            g_live--;
            delete p;
        });
        usize size = 0;

        explicit Blob(std::string t, usize s = 0) : text(std::move(t)), size(s) { g_live++; }
        usize byteSize() const { return size; }
};

struct BlobData {
        std::string text;
        usize size = 1000;
        usize byteSize() const { return size; }
};

// "pack" files: one Blob per line as "pack#<line number>"; "@file" loads another Blob file.
struct Pack {
        std::vector<AssetHandle<Blob>> blobs;
};
struct PackData {
        std::vector<std::string> lines;
};

std::atomic<int> g_decodes{0};
std::atomic<bool> g_hold{false}; // blocks decoders until cleared
std::atomic<bool> g_pausing{false}; // a "pause" line's upload is under way

void registerTestTypes(AssetLibrary& library) {
    library.setDecoder<Blob, BlobData>({".txt"}, [](DecodeContext& context) -> Result<BlobData> {
        g_decodes++;
        while (g_hold) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return context.readFile(context.file()).and_then([](const std::vector<u8>& bytes) -> Result<BlobData> {
            std::string text(bytes.begin(), bytes.end());
            if (text == "throw") {
                throw std::runtime_error("decoder threw");
            }
            if (text == "bad") {
                return std::unexpected("bad contents");
            }
            return BlobData{std::move(text)};
        });
    });
    library.setUploader<Blob, BlobData>([](UploadContext&, BlobData&& data) -> Result<Blob> {
        if (data.text == "bad upload") {
            return std::unexpected("bad upload");
        }
        return Blob(std::move(data.text), data.size);
    });
    library.setDecoder<Pack, PackData>({".pack"}, [](DecodeContext& context) -> Result<PackData> {
        return context.readFile(context.file()).transform([](const std::vector<u8>& bytes) {
            PackData pack;
            std::string line;
            for (const u8 c : bytes) {
                if (c == '\n') {
                    pack.lines.push_back(std::exchange(line, {}));
                } else {
                    line += static_cast<char>(c);
                }
            }
            return pack;
        });
    });
    library.setUploader<Pack, PackData>([](UploadContext& context, PackData&& data) -> Result<Pack> {
        Pack pack;
        for (usize i = 0; i < data.lines.size(); i++) {
            const std::string& line = data.lines[i];
            if (line == "fail") {
                return std::unexpected("pack refused");
            }
            if (line == "pause") { // a slow upload: other threads carry on meanwhile
                g_pausing = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(60));
                g_pausing = false;
                continue;
            }
            if (line.starts_with("@")) {
                pack.blobs.push_back(context.load<Blob>(AssetPath{context.path().file.parent_path() / line.substr(1)}));
            } else if (line.starts_with("value ")) { // resident at once, as glTF materials are
                pack.blobs.push_back(context.publishValue<Blob>(std::to_string(i), Blob(line.substr(6))));
            } else if (line.starts_with("job ")) {
                pack.blobs.push_back(context.publishJob<Blob, BlobData>(std::to_string(i), [line]() -> Result<BlobData> {
                    return BlobData{line.substr(4)};
                }));
            } else {
                pack.blobs.push_back(context.publish<Blob>(std::to_string(i), BlobData{line}));
            }
        }
        return pack;
    });
    library.setContainer<Blob, Pack>({".pack"});
}

Threading g_threading = Threading::FrameThread; // every test runs once with each

LibraryConfig cfg(LibraryConfig config) {
    config.threading = g_threading;
    return config;
}

LibraryConfig tight() {
    return cfg({.worker_threads = 4, .memory_budget = 0});
}

// After a release, before checking it was freed: update() evicts on FrameThread; on OwnThread
// the library thread does it in its own time, and waitAll() waits for that.
void settle(AssetLibrary& library) {
    library.update();
    if (g_threading == Threading::OwnThread) {
        library.waitAll();
    }
}

void pump(AssetLibrary& library, const std::function<bool()>& done, int ms = 3000) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!done() && std::chrono::steady_clock::now() < until) {
        library.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void testPaths() {
    CHECK(AssetPath("a/b.glb#mesh/0").file == "a/b.glb");
    CHECK(AssetPath("a/b.glb#mesh/0").label == "mesh/0");
    CHECK(AssetPath("plain.png").label.empty());
    CHECK((AssetPath{fs::path("odd#name.png")}.file == "odd#name.png"));
}

// AssetNames: what a name means on disk, for each cooked layout the project file can describe.
void testNames() {
    const AssetNames plain;
    CHECK(plain.source("a/b.png") == "a/b.png"); // the default: relative to the working directory
    CHECK(plain.cooked("a/b.png", "srgb") == fs::path(".cooked/a/b.png@srgb.ktx2"));

    const fs::path root = g_dir / "names";
    const auto make = [&](std::string pattern, fs::path cooked_root) {
        return AssetNames::make({.source_root = root, .cooked_root = std::move(cooked_root), .cooked_name = std::move(pattern)});
    };
    const auto mirrored = make("{path}@{variant}.ktx2", g_dir / "cooked");
    CHECK(mirrored.has_value());
    if (mirrored) {
        CHECK(mirrored->source("textures/wood.png") == root / "textures/wood.png");
        CHECK(mirrored->source("/abs/x.png") == "/abs/x.png"); // absolute: as it is
        CHECK(mirrored->cooked("textures/wood.png", "srgb") == g_dir / "cooked/textures/wood.png@srgb.ktx2");
        CHECK(mirrored->cooked(root / "textures/wood.png", "linear") == g_dir / "cooked/textures/wood.png@linear.ktx2");
        CHECK(!mirrored->cooked("/elsewhere/wood.png", "srgb")); // outside the source root: no cooked file
        CHECK(!mirrored->cooked("../up.png", "srgb"));
        CHECK(mirrored->name(root / "textures" / ".." / "textures/wood.png") == fs::path("textures/wood.png"));
        CHECK(!mirrored->name(g_dir / "other.png"));
    }
    // Next to the source: the cooked root is the source root.
    const auto beside = make("{dir}/{stem}.{variant}.ktx2", root);
    CHECK(beside.has_value());
    if (beside) {
        CHECK(beside->cooked("textures/wood.png", "srgb") == root / "textures/wood.srgb.ktx2");
        CHECK(beside->cooked("top.png", "linear") == root / "top.linear.ktx2"); // an empty {dir} collapses
    }
    const auto flat = make("{stem}_{ext}_{variant}.ktx2", g_dir / "flat");
    CHECK(flat && flat->cooked("a/b/wood.png", "srgb") == g_dir / "flat/wood_png_srgb.ktx2");
    const auto typed = make("textures/{file}/{variant}.ktx2", g_dir / "typed");
    CHECK(typed && typed->cooked("x/wood.png", "srgb") == g_dir / "typed/textures/wood.png/srgb.ktx2");

    const auto error = [&](std::string pattern) {
        const auto made = make(std::move(pattern), g_dir / "c");
        return made ? std::string() : made.error();
    };
    CHECK(error("{path}.ktx2").find("must contain {variant}") != std::string::npos);
    CHECK(error("{path}@{varaint}.ktx2").find("unknown `{varaint}`") != std::string::npos);
    CHECK(error("{path@{variant}.ktx2").find("unknown") != std::string::npos);
    CHECK(error("{path}@{variant").find("no `}`") != std::string::npos);
    CHECK(error("path}@{variant}").find("no `{`") != std::string::npos);
    CHECK(error("../{path}@{variant}").find("`..`") != std::string::npos);
}

// A library with a source root: a relative name loads from under it, and is the same asset as
// the file's absolute path.
void testNamedLoads() {
    const fs::path root = g_dir / "named";
    fs::create_directories(root / "sub");
    std::ofstream(root / "sub/n.txt", std::ios::binary) << "by name";
    LibraryConfig config = tight();
    config.names = *AssetNames::make({.source_root = root});
    AssetLibrary library(config);
    registerTestTypes(library);
    CHECK(library.resolve("sub/n.txt") == AssetLibrary::canonical(root / "sub/n.txt"));
    const auto by_name = library.load<Blob>("sub/n.txt");
    const auto by_path = library.load<Blob>(root / "sub/n.txt");
    CHECK(by_name == by_path);
    library.waitAll();
    CHECK(library.get(by_name) != nullptr && library.get(by_name)->text == "by name");
    const auto missing = library.load<Blob>("sub/none.txt");
    library.waitAll();
    CHECK(library.state(missing) == AssetState::Failed);
    LibraryConfig changed = library.config();
    changed.names = AssetNames(); // fixed at construction: setConfig keeps the library's own
    library.setConfig(changed);
    CHECK(library.resolve("sub/n.txt") == AssetLibrary::canonical(root / "sub/n.txt"));
    CHECK(library.config().names.layout().source_root == root);
}

void testJobPool() {
    std::vector<int> order;
    std::atomic<bool> gate{false};
    {
        JobPool pool(1);
        std::atomic<bool> started{false};
        pool.enqueue(0, [&] {
            started = true;
            while (!gate) {
                std::this_thread::yield();
            }
        });
        while (!started) {
            std::this_thread::yield();
        }
        std::atomic<int> done{0};
        pool.enqueue(1, [&] { order.push_back(1); done++; });
        pool.enqueue(5, [&] { order.push_back(5); done++; });
        const auto raised = pool.enqueue(0, [&] { order.push_back(9); done++; });
        const auto cancelled = pool.enqueue(7, [&] { order.push_back(7); done++; });
        pool.setPriority(raised, 9);
        CHECK(pool.cancel(cancelled));
        CHECK(!pool.cancel(cancelled));
        gate = true;
        while (done < 3) {
            std::this_thread::yield();
        }
        CHECK((order == std::vector<int>{9, 5, 1}));

        pool.setPaused(true);
        std::atomic<bool> ran{false};
        pool.enqueue(0, [&] { ran = true; });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(!ran);
        pool.setPaused(false);
        while (!ran) {
            std::this_thread::yield();
        }
    }
    JobPool dropped(2); // queued jobs die with the pool without running
    for (int i = 0; i < 100; i++) {
        dropped.enqueue(0, [] { std::this_thread::sleep_for(std::chrono::milliseconds(1)); });
    }
}

void testLoadAndShare() {
    AssetLibrary library(tight());
    registerTestTypes(library);
    write("a.txt", "hello");
    g_decodes = 0;
    const auto a = library.load<Blob>(g_dir / "a.txt");
    CHECK(static_cast<bool>(a));
    CHECK(library.get(a) == nullptr); // valid handle, nothing yet
    CHECK(library.state(a) == AssetState::Loading || library.state(a) == AssetState::Uploading);
    const auto b = library.load<Blob>(g_dir / "." / "x" / ".." / "a.txt");
    CHECK(a == b);
    library.waitAll();
    CHECK(library.get(a) != nullptr && library.get(a)->text == "hello");
    CHECK(library.state(a) == AssetState::Ready);
    CHECK(g_decodes == 1);
    CHECK(library.version(a) == 1);
    CHECK(library.get(AssetHandle<Blob>{}) == nullptr);
    library.getMut(a)->text = "edited";
    CHECK(library.get(b)->text == "edited");
}

void testFailures() {
    AssetLibrary library(tight());
    registerTestTypes(library);
    library.setFallbacks<Blob>(Blob("loading"), Blob("error"));
    const auto missing = library.load<Blob>(g_dir / "nope.txt");
    const auto bad = library.load<Blob>(write("bad.txt", "bad"));
    const auto thrown = library.load<Blob>(write("throw.txt", "throw"));
    const auto upload = library.load<Blob>(write("badup.txt", "bad upload"));
    const auto unknown = library.load<Blob>(write("x.weird", "x"));
    const auto directory = library.load<Blob>(g_dir / "dir.txt");
    fs::create_directory(g_dir / "dir.txt");
    if (g_threading == Threading::FrameThread) { // on OwnThread it may have failed already
        CHECK(library.get(missing)->text == "loading");
    }
    library.waitAll();
    for (const auto handle : {missing, bad, thrown, upload, unknown, directory}) {
        CHECK(library.state(handle) == AssetState::Failed);
        CHECK(library.tryGet(handle) == nullptr);
        CHECK(library.get(handle)->text == "error");
        CHECK(!library.error(handle).empty());
    }
    CHECK(library.error(thrown) == "decoder threw");

    // A failed asset is retried by the next scope that wants it.
    Scope scope = library.createScope();
    const auto later = scope.load<Blob>(g_dir / "later.txt");
    scope.wait();
    CHECK(library.state(later) == AssetState::Failed);
    CHECK(scope.progress().failed == 1);
    scope.release();
    write("later.txt", "now here");
    CHECK(scope.load<Blob>(g_dir / "later.txt") == later);
    scope.wait();
    CHECK(library.get(later)->text == "now here");
}

void testScopes() {
    const int live = g_live;
    AssetLibrary library(tight());
    registerTestTypes(library);
    const fs::path shared = write("shared.txt", "shared");
    const fs::path only = write("only.txt", "only");
    Scope one = library.createScope();
    {
        Scope two = library.createScope();
        const auto s = one.load<Blob>(shared);
        two.load<Blob>(shared);
        const auto o = two.load<Blob>(only);
        two.wait();
        CHECK(two.progress().complete() && two.progress().total == 2);
        CHECK(g_live == live + 2);
        two.release();
        settle(library);
        CHECK(library.get(s) != nullptr); // still in `one`
        CHECK(library.get(o) == nullptr && library.state(o) == AssetState::Unloaded);
        CHECK(g_live == live + 1);
        // Same handle works again after eviction.
        CHECK(two.load<Blob>(only) == o);
        two.wait();
        CHECK(library.get(o)->text == "only" && library.version(o) == 2);
        Scope moved = std::move(two);
        settle(library);
        CHECK(library.get(o) != nullptr);
    }
    one.release();
    settle(library);
    CHECK(g_live == live);
    CHECK(library.stats().resident_bytes == 0);
}

void testRuntimeAssets() {
    const int live = g_live;
    AssetLibrary library(tight());
    Scope scope = library.createScope();
    const auto a = scope.add(Blob("made", 10));
    CHECK(library.get(a)->text == "made");
    settle(library);
    CHECK(library.get(a) != nullptr);
    scope.release();
    settle(library);
    CHECK(library.get(a) == nullptr);
    const auto b = scope.add(Blob("second"));
    CHECK(a.index == b.index && a.generation != b.generation); // slot reused, old handle stale
    CHECK(library.get(a) == nullptr && library.get(b)->text == "second");
    library.clear();
    CHECK(library.get(b) == nullptr);
    CHECK(g_live == live);
}

void testCancellation() {
    const int live = g_live;
    AssetLibrary library(cfg({.worker_threads = 1, .memory_budget = 0}));
    registerTestTypes(library);
    g_hold = true;
    g_decodes = 0;
    Scope scope = library.createScope();
    std::vector<AssetHandle<Blob>> handles;
    for (int i = 0; i < 20; i++) {
        handles.push_back(scope.load<Blob>(write("c" + std::to_string(i) + ".txt", "c")));
    }
    while (g_decodes == 0) {
        std::this_thread::yield();
    }
    scope.release(); // 1 running, 19 queued
    g_hold = false;
    library.waitAll();
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    settle(library);
    CHECK(g_decodes == 1);
    CHECK(g_live == live);
    for (const auto handle : handles) {
        CHECK(library.state(handle) == AssetState::Unloaded);
    }
    CHECK(library.stats().decoded_bytes_waiting == 0);
}

void testPriority() {
    AssetLibrary library(cfg({.worker_threads = 1}));
    registerTestTypes(library);
    g_hold = true;
    g_decodes = 0;
    library.load<Blob>(write("first.txt", "f"));
    while (g_decodes == 0) {
        std::this_thread::yield();
    }
    const auto low = library.load<Blob>(write("low.txt", "l"), priority::Background);
    const auto mid = library.load<Blob>(write("mid.txt", "m"));
    library.setPriority(low, priority::High);
    LibraryConfig config = library.config();
    config.upload_bytes = 0; // one upload per update
    library.setConfig(config);
    g_hold = false;
    pump(library, [&] { return library.state(low) == AssetState::Ready; });
    CHECK(library.state(low) == AssetState::Ready);
    CHECK(library.state(mid) != AssetState::Ready);
    library.waitAll();
    CHECK(library.state(mid) == AssetState::Ready);
}

void testUploadBudget() {
    AssetLibrary library(cfg({.worker_threads = 4, .upload_ms = 1000.0f, .upload_bytes = 2500}));
    registerTestTypes(library);
    std::vector<AssetHandle<Blob>> handles;
    for (int i = 0; i < 10; i++) {
        handles.push_back(library.load<Blob>(write("u" + std::to_string(i) + ".txt", "u")));
    }
    usize most = 0;
    int updates = 0;
    pump(library, [&] {
        most = std::max(most, library.stats().uploads_last_update);
        updates++;
        return std::ranges::all_of(handles, [&](auto h) { return library.state(h) == AssetState::Ready; });
    });
    CHECK(most == 2); // 1000-byte items (plus sizeof) under 2500
    CHECK(updates > 5);
}

void testMemoryBudget() {
    AssetLibrary library(cfg({.worker_threads = 2, .memory_budget = 3500}));
    registerTestTypes(library);
    Scope scope = library.createScope();
    std::vector<AssetHandle<Blob>> handles;
    for (int i = 0; i < 5; i++) {
        handles.push_back(scope.load<Blob>(write("m" + std::to_string(i) + ".txt", "m")));
        scope.wait();
    }
    CHECK(library.stats().resident_assets == 5); // in use: over budget but never evicted
    CHECK(library.stats().evictable_bytes == 0);
    scope.release();
    CHECK(library.get(handles[0]) != nullptr); // touched last, so evicted last
    settle(library);
    CHECK(library.stats().resident_bytes <= 3500);
    CHECK(library.stats().resident_assets == 3);
    Scope again = library.createScope(); // cache hit: no new decode
    g_decodes = 0;
    for (const auto handle : handles) {
        if (library.tryGet(handle) != nullptr) {
            again.retain(handle);
        }
    }
    again.wait();
    CHECK(g_decodes == 0);
}

void testDecodedBackpressure() {
    AssetLibrary library(cfg({.worker_threads = 4, .upload_bytes = 0, .decoded_budget = 3000}));
    registerTestTypes(library);
    for (int i = 0; i < 60; i++) {
        library.load<Blob>(write("d" + std::to_string(i) + ".txt", "d"));
    }
    library.waitAll();
    CHECK(library.stats().resident_assets == 60); // pausing workers must never deadlock
}

void testContainers() {
    const int live = g_live;
    AssetLibrary library(tight());
    registerTestTypes(library);
    write("ext.txt", "external");
    const fs::path file = write("p.pack", "zero\njob one\n@ext.txt\n");
    {
        Scope scope = library.createScope();
        const auto pack = scope.load<Pack>(file);
        scope.wait();
        CHECK(scope.progress().total == 4 && scope.progress().complete());
        const AssetRef<Pack> p = library.get(pack);
        CHECK(p != nullptr && p->blobs.size() == 3);
        CHECK(library.get(p->blobs[0])->text == "zero");
        CHECK(library.get(p->blobs[1])->text == "one");
        CHECK(library.get(p->blobs[2])->text == "external");
        CHECK(library.load<Blob>(g_dir / "ext.txt") == p->blobs[2]); // now also pinned by the library
    }
    settle(library);
    CHECK(g_live == live + 1);

    // A labelled child by itself brings its file in, and keeps it.
    Scope child_scope = library.createScope();
    const auto child = child_scope.load<Blob>(AssetPath{file, "1"});
    const auto absent = child_scope.load<Blob>(AssetPath{file, "77"});
    child_scope.wait();
    CHECK(library.get(child) != nullptr && library.get(child)->text == "one");
    CHECK(library.state(absent) == AssetState::Failed);
    settle(library);
    CHECK(library.get(child) != nullptr);
    const auto late = child_scope.load<Blob>(AssetPath{file, "88"}); // file already open
    CHECK(library.state(late) == AssetState::Failed);
    child_scope.release();
    settle(library);
    CHECK(library.get(child) == nullptr);
    CHECK(g_live == live + 1);

    // A failing container fails those waiting on it and leaks nothing it published.
    const fs::path broken = write("broken.pack", "x\ny\nfail\n");
    Scope failing = library.createScope();
    const auto waiting = failing.load<Blob>(AssetPath{broken, "9"});
    const auto missing_file = failing.load<Blob>(AssetPath{g_dir / "absent.pack", "0"});
    failing.wait();
    CHECK(library.state(waiting) == AssetState::Failed);
    CHECK(library.state(missing_file) == AssetState::Failed);
    failing.release();
    library.waitAll();
    settle(library);
    CHECK(g_live == live + 1);
    library.clear();
    CHECK(g_live == live);
}

void testCancelContainer() {
    const int live = g_live;
    AssetLibrary library(cfg({.worker_threads = 2, .upload_bytes = 0, .memory_budget = 0}));
    registerTestTypes(library);
    std::string lines;
    for (int i = 0; i < 50; i++) {
        lines += "line\njob line\n";
    }
    const fs::path file = write("big.pack", lines);
    for (int round = 0; round < 30; round++) {
        Scope scope = library.createScope();
        scope.load<Pack>(file);
        for (int i = 0; i < round; i++) {
            library.update();
        }
    }
    library.waitAll();
    settle(library);
    CHECK(g_live == live);
    CHECK(library.stats().resident_bytes == 0 && library.stats().decoded_bytes_waiting == 0);
}

void testReload() {
    const int live = g_live;
    AssetLibrary library(cfg({.worker_threads = 2, .memory_budget = 0, .hot_reload = true, .hot_reload_interval = 0.02f}));
    registerTestTypes(library);
    const fs::path file = write("r.txt", "one");
    const fs::path pack_file = write("r.pack", "a\nb\n");
    Scope scope = library.createScope();
    const auto blob = scope.load<Blob>(file);
    const auto pack = scope.load<Pack>(pack_file);
    const auto absent = scope.load<Blob>(g_dir / "appears.txt");
    scope.wait();
    const auto second = library.get(pack)->blobs[1];

    write("r.txt", "two!");
    pump(library, [&] { return library.version(blob) == 2; });
    CHECK(library.get(blob)->text == "two!");

    write("r.txt", "bad");
    pump(library, [&] { return !library.error(blob).empty(); });
    CHECK(library.state(blob) == AssetState::Ready && library.get(blob)->text == "two!"); // old one kept
    write("r.txt", "three");
    pump(library, [&] { return library.version(blob) == 3; });
    CHECK(library.get(blob)->text == "three" && library.error(blob).empty());

    write("appears.txt", "here");
    pump(library, [&] { return library.state(absent) == AssetState::Ready; });
    CHECK(library.get(absent) != nullptr && library.get(absent)->text == "here");

    write("r.pack", "changed\n"); // second line gone
    pump(library, [&] { return library.version(pack) == 2 && library.state(second) == AssetState::Failed; });
    library.waitAll();
    CHECK(library.get(pack)->blobs.size() == 1);
    CHECK(library.get(library.get(pack)->blobs[0])->text == "changed");
    CHECK(library.tryGet(second) == nullptr);

    const u32 version = library.version(blob);
    for (int i = 0; i < 100; i++) { // nothing changes: no reload loop
        library.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(library.version(blob) == version);

    scope.release();
    library.waitAll();
    settle(library);
    CHECK(g_live == live);
}

void testLibraryDiesFirst() {
    const int live = g_live;
    Scope survivor;
    {
        AssetLibrary library(tight());
        registerTestTypes(library);
        survivor = library.createScope();
        survivor.load<Blob>(write("s.txt", "s"));
        for (int i = 0; i < 50; i++) {
            survivor.load<Blob>(write("s" + std::to_string(i) + ".txt", "s"));
        }
        library.update(); // jobs still in flight
    }
    CHECK(survivor.progress().total == 0);
    CHECK(!survivor.load<Blob>(g_dir / "s.txt"));
    survivor.release();
    CHECK(g_live == live);
}

// Random scope churn, with every invariant checked by the asserts and g_live.
void testChurn() {
    const int live = g_live;
    {
        AssetLibrary library(cfg({.worker_threads = 4, .upload_bytes = 5000, .memory_budget = 20000}));
        registerTestTypes(library);
        std::vector<fs::path> files;
        for (int i = 0; i < 30; i++) {
            files.push_back(write("k" + std::to_string(i) + ".txt", i % 7 == 0 ? "bad" : "k"));
        }
        for (int i = 0; i < 10; i++) {
            files.push_back(write("k" + std::to_string(i) + ".pack", "x\njob y\n@k" + std::to_string(i) + ".txt\n" + (i % 4 == 0 ? "fail\n" : "")));
        }
        std::vector<Scope> scopes(8);
        u32 seed = 12345;
        const auto random = [&seed](u32 n) {
            seed = seed * 1664525u + 1013904223u;
            return (seed >> 16) % n;
        };
        for (int step = 0; step < 4000; step++) {
            Scope& scope = scopes[random(8)];
            switch (random(5)) {
                case 0:
                    scope = library.createScope();
                    break;
                case 1:
                    library.reload(scope.load<Blob>(files[random(30)]));
                    break;
                case 2:
                    scope.load<Pack>(files[30 + random(10)]);
                    break;
                case 3:
                    scope.load<Blob>(AssetPath{files[30 + random(10)], std::to_string(random(4))}, static_cast<i32>(random(10)));
                    break;
                default:
                    library.update();
            }
        }
        scopes.clear();
        library.waitAll();
        LibraryConfig config = library.config();
        config.memory_budget = 0;
        library.setConfig(config);
        settle(library);
        CHECK(library.stats().resident_bytes == 0);
        CHECK(library.stats().resident_assets == 0);
        CHECK(library.stats().decoded_bytes_waiting == 0);
        CHECK(g_live == live);
    }
    CHECK(g_live == live);
}

// Many threads asking for the same files at once, while the frame thread uploads: one slot and
// one decode per file, and the files stay until the last scope lets go. Readers call get()
// throughout, racing eviction. Run it under ThreadSanitizer (GAMEENGINE_SANITIZE=thread).
void testThreadedRequests() {
    const int live = g_live;
    AssetLibrary library(cfg({.worker_threads = 4, .upload_bytes = 4000, .memory_budget = 0}));
    registerTestTypes(library);
    constexpr int kFiles = 40;
    constexpr int kThreads = 8;
    std::vector<fs::path> files;
    for (int i = 0; i < kFiles; i++) {
        files.push_back(write("t" + std::to_string(i) + ".txt", "t" + std::to_string(i)));
    }
    const auto fileOf = [](int thread, int i) { return (i + thread * 5) % kFiles; }; // each thread its own order
    g_decodes = 0;

    std::vector<Scope> scopes(kThreads);
    std::vector<std::vector<AssetHandle<Blob>>> handles(kThreads);
    std::atomic<bool> go{false};
    std::atomic<int> finished{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; t++) {
        scopes[t] = library.createScope();
        threads.emplace_back([&, t] {
            while (!go) {
                std::this_thread::yield();
            }
            for (int i = 0; i < kFiles; i++) {
                handles[t].push_back(scopes[t].load<Blob>(files[fileOf(t, i)]));
                const AssetRef<Blob> blob = library.get(handles[t].back());
                CHECK(blob == nullptr || blob->text == "t" + std::to_string(fileOf(t, i)));
            }
            finished++;
        });
    }
    go = true;
    while (finished < kThreads) {
        library.update();
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    library.waitAll();
    CHECK(g_decodes == kFiles);
    for (int t = 0; t < kThreads; t++) {
        for (int i = 0; i < kFiles; i++) {
            CHECK(handles[t][i] == handles[0][fileOf(t, i)]);
        }
    }

    // Seven scopes let go at once from their threads, while a reader keeps calling get(). It
    // only looks at the pointer: running alongside update(), it may not use what it points at.
    std::atomic<bool> stop{false};
    std::thread reader([&] {
        while (!stop) {
            for (const auto handle : handles[0]) {
                const bool resident = library.tryGet(handle) != nullptr;
                const AssetState state = library.state(handle);
                CHECK(!resident || state == AssetState::Ready || state == AssetState::Unloaded);
            }
        }
    });
    threads.clear();
    for (int t = 1; t < kThreads; t++) {
        threads.emplace_back([&, t] { scopes[t].release(); });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    settle(library);
    CHECK(std::ranges::all_of(handles[0], [&](auto h) { return library.state(h) == AssetState::Ready; })); // scope 0 still holds them
    scopes[0].release();
    for (int i = 0; i < 20; i++) {
        settle(library);
    }
    stop = true;
    reader.join();
    CHECK(library.stats().resident_bytes == 0);
    CHECK(g_live == live);
}

// Uploaders run without the lock. What one has already published must survive that window,
// though nothing else holds it yet and the budget is 0: on OwnThread the library thread wakes
// (another thread's request finishes decoding during the pause) and evicts what it can.
void testUploadWindow() {
    const int live = g_live;
    {
        AssetLibrary library(tight());
        registerTestTypes(library);
        write("window.txt", "external");
        const fs::path other = write("window_other.txt", "other");
        Scope scope = library.createScope();
        const auto pack = scope.load<Pack>(write("window.pack", "value first\njob second\n@window.txt\npause\n"));
        std::thread requester([&] {
            while (!g_pausing) {
                std::this_thread::yield();
            }
            library.load<Blob>(other);
        });
        pump(library, [&] { return scope.progress().complete(); });
        requester.join();
        CHECK(scope.progress().complete() && scope.progress().failed == 0);
        const AssetRef<Pack> p = library.get(pack);
        CHECK(p != nullptr && p->blobs.size() == 3);
        if (p != nullptr && p->blobs.size() == 3) {
            CHECK(library.get(p->blobs[0]) != nullptr && library.get(p->blobs[0])->text == "first");
            CHECK(library.get(p->blobs[2]) != nullptr && library.get(p->blobs[2])->text == "external");
        }
    }
    CHECK(g_live == live);
}

// getMut() write-locks one asset: readers on other threads never see a half-made edit, a
// thread may read the same asset twice while a writer waits, and version() stays put.
void testWriteAccess() {
    AssetLibrary library(cfg({.worker_threads = 2}));
    registerTestTypes(library);
    Scope scope = library.createScope();
    const auto blob = scope.load<Blob>(write("write.txt", "x"));
    scope.wait();
    const u32 version = library.version(blob);
    {
        const AssetMut<Blob> b = library.getMut(blob);
        CHECK(b != nullptr);
        b->text = "0";
        b->size = 0;
    }
    CHECK(library.getMut(AssetHandle<Blob>{}) == nullptr);

    // Text and size always agree, except halfway through an edit.
    std::atomic<bool> stop{false};
    std::atomic<int> reads{0};
    std::atomic<int> torn{0};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; t++) {
        readers.emplace_back([&] {
            while (!stop) {
                const AssetRef<Blob> b = library.get(blob);
                torn += b == nullptr || b->text != std::to_string(b->size);
                reads++;
            }
        });
    }
    std::thread writer([&] {
        for (usize i = 1; i <= 2000; i++) {
            const AssetMut<Blob> b = library.getMut(blob);
            b->text = std::to_string(i);
            std::this_thread::yield();
            b->size = i;
        }
    });
    writer.join();
    stop = true;
    for (std::thread& reader : readers) {
        reader.join();
    }
    CHECK(torn == 0);
    CHECK(reads > 0);
    CHECK(library.get(blob)->text == "2000");
    CHECK(library.version(blob) == version);

    // A second read of the same asset doesn't queue behind a waiting writer.
    std::atomic<bool> wrote{false};
    std::thread waiting_writer;
    {
        const AssetRef<Blob> first = library.get(blob);
        waiting_writer = std::thread([&] {
            library.getMut(blob)->text = "after";
            wrote = true;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(20)); // the writer is asleep in getMut()
        {
            const AssetRef<Blob> second = library.get(blob);
            CHECK(second != nullptr && second->text == "2000");
        }
        CHECK(!wrote);
    }
    waiting_writer.join();
    CHECK(wrote && library.get(blob)->text == "after");
}

// A guard keeps its asset alive past an eviction: the frame thread's update() waits for it
// rather than freeing the asset under a reader on another thread.
void testGuardOutlivesEviction() {
    const int live = g_live;
    {
        AssetLibrary library(tight()); // no memory budget: evicted as soon as it is released
        registerTestTypes(library);
        Scope scope = library.createScope();
        const auto blob = scope.load<Blob>(write("alive.txt", "alive"));
        scope.wait();
        const int loaded = g_live;
        std::atomic<bool> holding{false};
        std::atomic<bool> intact{false};
        std::thread reader([&] {
            const AssetRef<Blob> b = library.get(blob);
            holding = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            intact = b != nullptr && b->text == "alive"; // freed under us = ASan use-after-free
        });
        while (!holding) {
            std::this_thread::yield();
        }
        scope.release();
        const auto start = std::chrono::steady_clock::now();
        settle(library); // evicts it, then frees it once the reader lets go
        const f64 waited_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
        reader.join();
        CHECK(intact);
        CHECK(waited_ms >= 30.0);
        CHECK(library.state(blob) == AssetState::Unloaded);
        CHECK(g_live == loaded - 1);
    }
    CHECK(g_live == live);
}

// A library with nothing to do costs nothing: workers and the library thread sleep, and a
// resident level under budget doesn't wake anything. Measured as this process's CPU time.
void testIdle() {
    AssetLibrary library(cfg({.worker_threads = 4}));
    registerTestTypes(library);
    Scope scope = library.createScope();
    for (int i = 0; i < 50; i++) {
        scope.load<Blob>(write("idle" + std::to_string(i) + ".txt", "idle"));
    }
    scope.wait();
    const std::clock_t start = std::clock();
    for (int i = 0; i < 20; i++) { // 20 frames, 10 ms apart
        library.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const f64 cpu_ms = 1000.0 * static_cast<f64>(std::clock() - start) / CLOCKS_PER_SEC;
    CHECK(cpu_ms < 20.0); // the frames' own update() calls are microseconds each
    CHECK(library.stats().pending_uploads == 0 && library.stats().loading == 0);
}

void testImages() {
    using graphics::primitives::scene::PixelData;
    PixelData pixels{.format = SG_PIXELFORMAT_SRGB8A8, .width = 5, .height = 3, .bytes = std::vector<u8>(5 * 3 * 4, 200), .levels = {}};
    loaders::buildMipChain(pixels);
    CHECK(pixels.levels.size() == 3); // 5x3, 2x1, 1x1
    CHECK(pixels.levels[1].size == 2 * 1 * 4 && pixels.levels[2].size == 4);
    CHECK(pixels.bytes.size() == 60 + 8 + 4);
    CHECK(pixels.bytes.back() == 200 && pixels.bytes[60] == 200); // a flat image stays flat

    // Black/white averages brighter in sRGB than the raw mean.
    PixelData checker{.format = SG_PIXELFORMAT_SRGB8A8, .width = 2, .height = 1, .bytes = {0, 0, 0, 255, 255, 255, 255, 255}, .levels = {}};
    loaders::buildMipChain(checker);
    CHECK(checker.bytes[8] == 188 && checker.bytes[11] == 255);
    checker = {.format = SG_PIXELFORMAT_RGBA8, .width = 2, .height = 1, .bytes = {0, 0, 0, 255, 255, 255, 255, 255}, .levels = {}};
    loaders::buildMipChain(checker);
    CHECK(checker.bytes[8] == 128);

    CHECK(!loaders::decodeImage(std::vector<u8>{1, 2, 3}, loaders::ColorSpace::Srgb));
    CHECK(!loaders::decodeImage({}, loaders::ColorSpace::Srgb));
}

// --- KTX2 ------------------------------------------------------------------------------------

// The checked-in cooked files (fixtures/, written by `cooker_test --update-fixtures`): next to
// sandbox.yaml, whose path the build bakes in.
fs::path fixturesDir() {
    return fs::path(GAMEENGINE_PROJECT).parent_path() / "asset_test" / "fixtures";
}

std::vector<u8> readBytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void put32(std::vector<u8>& bytes, usize at, u32 value) {
    std::memcpy(bytes.data() + at, &value, sizeof(value));
}
void put64(std::vector<u8>& bytes, usize at, u64 value) {
    std::memcpy(bytes.data() + at, &value, sizeof(value));
}
u32 get32(const std::vector<u8>& bytes, usize at) {
    u32 value = 0;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}
u64 get64(const std::vector<u8>& bytes, usize at) {
    u64 value = 0;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}

// The fixtures read; and every way a file can be broken comes back as an error, never a crash
// or a read out of bounds (ASan runs this too).
void testKtx2() {
    const struct {
            const char* name;
            sg_pixel_format format;
    } fixtures[] = {{"bc7_srgb.ktx2", SG_PIXELFORMAT_BC7_SRGBA}, {"bc5_linear.ktx2", SG_PIXELFORMAT_BC5_RG}, {"rgba8_srgb.ktx2", SG_PIXELFORMAT_SRGB8A8}};
    for (const auto& fixture : fixtures) {
        const std::vector<u8> bytes = readBytes(fixturesDir() / fixture.name);
        CHECK(!bytes.empty());
        const auto view = ktx2::parse(bytes);
        CHECK(view.has_value());
        if (!view) {
            std::printf("  %s: %s\n", fixture.name, view.error().c_str());
            continue;
        }
        CHECK(view->format.format == fixture.format);
        CHECK(view->width == 70 && view->height == 45);
        CHECK(view->levels.size() == 7); // 70x45 ... 1x1
        CHECK(view->levels.back().width == 1 && view->levels.back().height == 1);
        CHECK(view->levels[1].width == 35 && view->levels[1].height == 22);
        CHECK(view->value("KTXwriter") == "GameEngine cooker");
        const auto pixels = loaders::decodeKtx2(std::vector<u8>(bytes));
        CHECK(pixels && pixels->levels.size() == 7 && pixels->bytes.size() == bytes.size());
    }

    const std::vector<u8> good = readBytes(fixturesDir() / "bc7_srgb.ktx2");
    if (good.size() < 200) {
        return;
    }
    const auto fails = [](const std::vector<u8>& bytes, std::string_view why) {
        const auto view = ktx2::parse(bytes);
        if (view) {
            return false;
        }
        if (view.error().find(why) == std::string::npos) {
            std::printf("  expected an error about `%.*s`, got: %s\n", static_cast<int>(why.size()), why.data(), view.error().c_str());
            return false;
        }
        return true;
    };
    // Cut short anywhere: every length, from nothing to one byte short.
    bool every_cut_fails = true;
    for (usize length = 0; length < good.size(); ++length) {
        const std::vector<u8> cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length));
        every_cut_fails = every_cut_fails && !ktx2::parse(cut);
    }
    CHECK(every_cut_fails);

    const auto broken = [&](auto&& change) {
        std::vector<u8> bytes = good;
        change(bytes);
        return bytes;
    };
    const u32 dfd_offset = get32(good, 48);
    const u32 kvd_offset = get32(good, 56);
    const u64 level0 = ktx2::kLevelIndexOffset; // level 0's index entry
    CHECK(fails(broken([](auto& b) { b[1] = 'k'; }), "identifier"));
    CHECK(fails(broken([](auto& b) { put32(b, 12, 999); }), "VkFormat 999"));
    CHECK(fails(broken([](auto& b) { put32(b, 16, 4); }), "typeSize"));
    CHECK(fails(broken([](auto& b) { put32(b, 24, 0); }), "only 2D"));         // height 0: a 1D texture
    CHECK(fails(broken([](auto& b) { put32(b, 28, 1); }), "only 2D"));         // depth
    CHECK(fails(broken([](auto& b) { put32(b, 32, 2); }), "only 2D"));         // layers
    CHECK(fails(broken([](auto& b) { put32(b, 36, 6); }), "only 2D"));         // a cube
    CHECK(fails(broken([](auto& b) { put32(b, 40, 0); }), "mip levels"));      // "generate them"
    CHECK(fails(broken([](auto& b) { put32(b, 40, 8); }), "mip levels"));      // more than the chain
    CHECK(fails(broken([](auto& b) { put32(b, 44, 2); }), "supercompression")); // Zstd
    CHECK(fails(broken([](auto& b) { put64(b, 72, 16); }), "global data"));
    CHECK(fails(broken([&](auto& b) { put64(b, level0 + 8, get64(b, level0 + 8) + 1); }), "level 0"));  // length off by one
    CHECK(fails(broken([&](auto& b) { put64(b, level0 + 16, get64(b, level0 + 16) - 1); }), "level 0")); // uncompressed length
    CHECK(fails(broken([&](auto& b) { put64(b, level0, b.size()); }), "out of bounds"));                // offset past the end
    CHECK(fails(broken([&](auto& b) { put64(b, level0, ~u64{0} - 8); }), "out of bounds"));             // offset + length overflows
    const u64 level6 = ktx2::kLevelIndexOffset + 6 * ktx2::kLevelIndexEntrySize; // the 1x1 level, stored first
    CHECK(fails(broken([&](auto& b) { put64(b, level6, get64(b, level6) + 4); }), "aligned"));
    CHECK(fails(broken([&](auto& b) { put32(b, 52, static_cast<u32>(b.size())); }), "data format descriptor"));
    CHECK(fails(broken([&](auto& b) { put32(b, dfd_offset, 12); }), "data format descriptor"));
    CHECK(fails(broken([&](auto& b) { put32(b, 60, static_cast<u32>(b.size())); }), "key/value data"));
    CHECK(fails(broken([&](auto& b) { put32(b, kvd_offset, 100000); }), "runs past"));
    CHECK(fails(broken([&](auto& b) { b[kvd_offset + 4] = 0; }), "no key"));
    CHECK(ktx2::parse(good).has_value()); // and the untouched file still reads
    CHECK(!loaders::decodeKtx2(broken([](auto& b) { b[1] = 'k'; })));
}

// AssetMode::Cooked's lookup in the image decoder, without a GPU: which file a source name
// loads, for each thing that can be true of its cooked file. (Fresh, with a recorded source,
// needs a file the cooker wrote: cooker_test covers checkSource; texture_test and ./check gpu
// the whole path.)
void testCookedLookup() {
    using graphics::primitives::scene::PixelData;
    const fs::path root = g_dir / "cooked_lookup";
    const fs::path out = root / ".cooked";
    fs::create_directories(out / "tex");
    fs::create_directories(root / "tex");
    const auto names = AssetNames::make({.source_root = root, .cooked_root = out});
    CHECK(names.has_value());
    if (!names) {
        return;
    }
    loaders::CookedLookup lookup{.names = *names};
    lookup.sampleable.fill(true);
    const auto decode = [&](const fs::path& file, std::string label, const loaders::CookedLookup* with) {
        DecodeContext context(AssetPath{file, std::move(label)});
        return loaders::decodeImageFile(context, with);
    };
    const auto copyFixture = [&](const char* fixture, const fs::path& to) {
        fs::create_directories(to.parent_path());
        fs::copy_file(fixturesDir() / fixture, to, fs::copy_options::overwrite_existing);
    };
    loaders::resetCookedStats();

    // No source, a cooked file: a shipped game. Trusted.
    copyFixture("bc7_srgb.ktx2", out / "tex/shipped.png@srgb.ktx2");
    auto pixels = decode(root / "tex/shipped.png", "", &lookup);
    CHECK(pixels && pixels->format == SG_PIXELFORMAT_BC7_SRGBA && pixels->width == 70);
    CHECK(loaders::cookedStats().cooked == 1);

    // A source, and a cooked file that doesn't say what it was cooked from: stale, the source.
    testing::writeTga(root / "tex/edited.tga", 16, 1);
    copyFixture("bc7_srgb.ktx2", out / "tex/edited.tga@srgb.ktx2");
    pixels = decode(root / "tex/edited.tga", "srgb", &lookup);
    CHECK(pixels && pixels->format == SG_PIXELFORMAT_SRGB8A8 && pixels->width == 16);
    CHECK(loaders::cookedStats().stale == 1);
    pixels = decode(root / "tex/edited.tga", "srgb", &lookup); // warned once; counted again
    CHECK(loaders::cookedStats().stale == 2);

    // Not cooked: the source.
    testing::writeTga(root / "tex/plain.tga", 8, 2);
    pixels = decode(root / "tex/plain.tga", "linear", &lookup);
    CHECK(pixels && pixels->format == SG_PIXELFORMAT_RGBA8 && pixels->width == 8);
    CHECK(loaders::cookedStats().missing == 1);

    // Asked for as data (linear), cooked as colour: the wrong file, the source.
    copyFixture("bc7_srgb.ktx2", out / "tex/plain.tga@linear.ktx2");
    pixels = decode(root / "tex/plain.tga", "linear", &lookup);
    CHECK(pixels && pixels->format == SG_PIXELFORMAT_RGBA8);
    CHECK(loaders::cookedStats().unusable == 1);
    // The right colour space (BC5 is data), but a format this "GPU" can't sample: the source.
    copyFixture("bc5_linear.ktx2", out / "tex/plain.tga@linear.ktx2");
    loaders::CookedLookup no_bc = lookup;
    no_bc.sampleable.fill(false);
    pixels = decode(root / "tex/plain.tga", "linear", &no_bc);
    CHECK(pixels && pixels->format == SG_PIXELFORMAT_RGBA8);
    CHECK(loaders::cookedStats().unusable == 2);
    // With the format sampleable and no source to compare with (removed): the BC5 file.
    fs::remove(root / "tex/plain.tga");
    pixels = decode(root / "tex/plain.tga", "linear", &lookup);
    CHECK(pixels && pixels->format == SG_PIXELFORMAT_BC5_RG);
    // A broken cooked file: the source (here none: the load fails, as it would uncooked).
    std::ofstream(out / "tex/plain.tga@linear.ktx2") << "not a ktx2";
    CHECK(!decode(root / "tex/plain.tga", "linear", &lookup));
    CHECK(loaders::cookedStats().unusable == 3);

    // Outside the source root, nothing is cooked for it; and no lookup (AssetMode::Source) never looks.
    testing::writeTga(g_dir / "outside.tga", 4, 3);
    CHECK(decode(g_dir / "outside.tga", "", &lookup).has_value());
    CHECK(decode(root / "tex/shipped.png", "", nullptr).has_value() == false); // no source, no lookup: fails
    CHECK(loaders::cookedStats().cooked == 2);
}

void testGltf() {
    // One triangle, no normals or uvs, used by two root nodes.
    const std::string buffer = "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAA=";
    const auto document = [&](const std::string& index_accessor_count) {
        return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],
        "nodes":[{"mesh":0},{"mesh":0,"translation":[5,0,0]}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1},{"attributes":{"POSITION":0},"mode":1}]}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
                     {"bufferView":1,"componentType":5123,"count":)" + index_accessor_count + R"(,"type":"SCALAR"}],
        "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],
        "buffers":[{"byteLength":44,"uri":")" + buffer + R"("}]})";
    };
    DecodeContext good(AssetPath{write("tri.gltf", document("3"))});
    const auto gltf = loaders::decodeGltf(good);
    CHECK(gltf.has_value());
    if (gltf) {
        CHECK(gltf->meshes.size() == 1); // shared by both nodes; the line primitive is skipped
        CHECK(gltf->parts.size() == 2 && gltf->root_count == 2);
        CHECK(gltf->parts[1].transform(0, 3) == 5.0f);
        CHECK(gltf->meshes[0].data.vertices[0].normal.isApprox(Eigen::Vector3f::UnitZ())); // generated
        CHECK(gltf->meshes[0].label == "mesh/0/0");
        CHECK(gltf->materials.size() == 1);
    }
    DecodeContext overrun(AssetPath{write("overrun.gltf", document("300"))});
    CHECK(!loaders::decodeGltf(overrun));
    DecodeContext garbage(AssetPath{write("garbage.glb", "not a glb")});
    CHECK(!loaders::decodeGltf(garbage));
    DecodeContext empty(AssetPath{write("empty.gltf", R"({"asset":{"version":"2.0"}})")});
    CHECK(!loaders::decodeGltf(empty));
    DecodeContext no_buffer(AssetPath{write("nobuf.gltf", R"({"asset":{"version":"2.0"},"scenes":[{}],"buffers":[{"byteLength":4,"uri":"gone.bin"}]})")});
    CHECK(!loaders::decodeGltf(no_buffer));
}

} // namespace

// FrameHooks on its own, then a library that updates itself through it (app::Context's path).
void testFrameHooks() {
    utils::FrameHooks hooks;
    std::vector<int> order;
    utils::FrameHooks::Handle second;
    utils::FrameHooks::Handle late;
    utils::FrameHooks::Handle first = hooks.add([&] { order.push_back(1); });
    second = hooks.add([&] {
        order.push_back(2);
        // Removes itself while running, and adds one that first runs on the next run().
        second.reset();
        late = hooks.add([&] { order.push_back(3); });
    });
    hooks.run();
    CHECK((order == std::vector<int>{1, 2}));
    order.clear();
    hooks.run();
    CHECK((order == std::vector<int>{1, 3}));
    utils::FrameHooks::Handle moved = std::move(first);
    CHECK(!first && moved);
    moved.reset();
    late.reset();
    CHECK(hooks.size() == 0);

    write("hooked.txt", "auto");
    write("manual.txt", "manual");
    {
        AssetLibrary library(hooks, tight());
        registerTestTypes(library);
        CHECK(hooks.size() == 1 && library.autoUpdate());
        // Nothing calls update() here: the hook does.
        const auto hooked = library.load<Blob>(g_dir / "hooked.txt");
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (library.state(hooked) != AssetState::Ready && std::chrono::steady_clock::now() < until) {
            hooks.run();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(library.state(hooked) == AssetState::Ready);

        // Off: the hook skips update(), so nothing is installed until it is back on.
        library.setAutoUpdate(false);
        CHECK(!library.autoUpdate());
        const auto manual = library.load<Blob>(g_dir / "manual.txt");
        for (int i = 0; i < 100; i++) {
            hooks.run();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(library.state(manual) != AssetState::Ready);
        library.setAutoUpdate(true);
        for (int i = 0; i < 3000 && library.state(manual) != AssetState::Ready; i++) {
            hooks.run();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(library.state(manual) == AssetState::Ready);
    }
    // The library took its hook with it, and running afterwards touches nothing (ASan).
    CHECK(hooks.size() == 0);
    hooks.run();
    // Built without hooks: manual.
    CHECK(!AssetLibrary().autoUpdate());
}

int main() {
    initLog(1024 * 1024);
    const fs::path base = fs::temp_directory_path() / ("asset_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

    const std::vector<std::pair<const char*, void (*)()>> tests = {
        {"paths", testPaths},
        {"names", testNames},
        {"named loads", testNamedLoads},
        {"job pool", testJobPool},
        {"load and share", testLoadAndShare},
        {"failures", testFailures},
        {"scopes", testScopes},
        {"runtime assets", testRuntimeAssets},
        {"cancellation", testCancellation},
        {"priority", testPriority},
        {"upload budget", testUploadBudget},
        {"memory budget", testMemoryBudget},
        {"decoded backpressure", testDecodedBackpressure},
        {"containers", testContainers},
        {"cancel container", testCancelContainer},
        {"reload", testReload},
        {"library dies first", testLibraryDiesFirst},
        {"churn", testChurn},
        {"threaded requests", testThreadedRequests},
        {"upload window", testUploadWindow},
        {"write access", testWriteAccess},
        {"guard outlives eviction", testGuardOutlivesEviction},
        {"idle", testIdle},
        {"images", testImages},
        {"ktx2", testKtx2},
        {"cooked lookup", testCookedLookup},
        {"gltf", testGltf},
        {"frame hooks", testFrameHooks},
    };
    for (const Threading threading : {Threading::FrameThread, Threading::OwnThread}) {
        g_threading = threading;
        g_dir = base / (threading == Threading::FrameThread ? "frame_thread" : "own_thread"); // fresh files per pass
        fs::create_directories(g_dir);
        std::printf("-- %s\n", threading == Threading::FrameThread ? "Threading::FrameThread" : "Threading::OwnThread");
        for (const auto& [name, test] : tests) {
            const int before = g_failures;
            test();
            std::printf("%s  %s\n", g_failures == before ? "ok  " : "FAIL", name);
        }
    }
    fs::remove_all(base);
    std::printf("%d checks, %d failed\n", g_checks.load(), g_failures.load());
    return g_failures == 0 ? 0 : 1;
}
