// Headless checks of config schemas: tools/idl/gen_cpp.py's code for config_test.idl, read
// through src/engine/config/. Defaults, good YAML, missing keys, every kind of bad value (each
// reported with its line and key path, and leaving the default), YAML syntax errors, writing
// and reading back, and the schema tables; then config::Project (file, profile and --set
// layered, the command line) and the engine's own sections (engine.idl).
//   ./run config_test              exits non-zero if anything fails
//   ./run config_test file.yaml    prints what's wrong with file.yaml, read as config_test.idl

#define RLOG_IMPLEMENTATION // the engine logs through devtools' rlog: one program, one implementation
#include <rlog.h>

#include <engine/assets/asset_library.hpp>
#include <engine/config/project.hpp>
#include <engine/config/schema.hpp>
#include <engine/config/sections.hpp>
#include <idl/config_test.hpp>
#include <idl/engine.hpp>

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(condition)                                                                    \
    do {                                                                                    \
        g_checks++;                                                                         \
        if (!(condition)) {                                                                 \
            g_failures++;                                                                   \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #condition);              \
        }                                                                                   \
    } while (0)

struct Loaded {
        sample::Settings settings;
        config::Errors errors;
};

Loaded loadText(std::string_view text) {
    Loaded out;
    const config::Document document = config::Document::parse("test.yaml", text, out.errors);
    config::load(document, out.settings, out.errors);
    return out;
}

// Whether some error is at line with this path, and its message contains text.
bool hasError(const config::Errors& errors, std::size_t line, std::string_view path, std::string_view text) {
    for (const config::Error& error : errors.list()) {
        if (error.line == line && error.path == path && error.message.find(text) != std::string::npos) {
            return true;
        }
    }
    std::printf("  no error at line %zu, path `%s`, containing `%.*s`; got:\n%s", line, std::string(path).c_str(),
                static_cast<int>(text.size()), text.data(), errors.format().c_str());
    return false;
}

void defaults() {
    const Loaded empty = loadText("");
    CHECK(empty.errors.empty());
    CHECK(empty.settings == sample::Settings{});
    const sample::Settings& s = empty.settings;
    CHECK(s.source == "assets");
    CHECK(s.hot_reload);
    CHECK(s.memory_budget_mb == 512);
    CHECK(s.offset == -3);
    CHECK(s.quality == 0.5f);
    CHECK(s.huge == 18446744073709551615ULL);
    CHECK(s.tiny == -128);
    CHECK(s.byte == 200);
    CHECK(s.fallback == sample::Format::rgba8);
    CHECK(s.window.width == 1280 && s.window.height == 720 && s.window.title == "GameEngine");
    CHECK(s.rules.empty() && !s.note && !s.second_window);
    std::printf("ok    defaults\n");
}

void good() {
    const Loaded loaded = loadText(R"(
source: data
hot_reload: false
memory_budget_mb: 1024
offset: -7
quality: 0.75
huge: 5
tiny: 12
byte: 0
fallback: bc5
window: { width: 800, title: "Hello: world" }
rules:
  - { match: "**/*_nor*", format: bc5 }
  - match: "**"
tags: [a, b]
formats: [bc7, rgba8]
levels: [1, 10]
note: hi
second_window: { height: 100 }
)");
    CHECK(loaded.errors.empty());
    const sample::Settings& s = loaded.settings;
    CHECK(s.source == "data");
    CHECK(!s.hot_reload);
    CHECK(s.memory_budget_mb == 1024);
    CHECK(s.offset == -7);
    CHECK(s.quality == 0.75f);
    CHECK(s.huge == 5 && s.tiny == 12 && s.byte == 0);
    CHECK(s.fallback == sample::Format::bc5);
    CHECK(s.window.width == 800 && s.window.height == 720 && s.window.title == "Hello: world");
    CHECK(s.rules.size() == 2);
    CHECK(s.rules.size() == 2 && s.rules[0].match == "**/*_nor*" && s.rules[0].format == sample::Format::bc5);
    CHECK(s.rules.size() == 2 && s.rules[1].match == "**" && s.rules[1].format == sample::Format::bc7);
    CHECK((s.tags == std::vector<std::string>{"a", "b"}));
    CHECK((s.formats == std::vector<sample::Format>{sample::Format::bc7, sample::Format::rgba8}));
    CHECK((s.levels == std::vector<std::int32_t>{1, 10}));
    CHECK(s.note == "hi");
    CHECK(s.second_window && s.second_window->height == 100 && s.second_window->width == 1280);
    CHECK(s.scale == 2.25); // not in the text: the default
    std::printf("ok    good document, missing keys keep their defaults\n");
}

void bad() {
    // Line numbers are 1-based: line 1 is "memory_budget_mb".
    const Loaded loaded = loadText(R"(memory_budget_mb: 70000
hot_reload: maybe
offset: twelve
quality: 1.5
fallback: bc9
windw: {}
window: { width: 20, height: -4, depth: 3 }
rules:
  - { match: x, format: nope }
  - 3
tags: { a: 1 }
levels: [5, 0, 11]
byte: 256
tiny: -129
source: [a]
source: b
)");
    const config::Errors& e = loaded.errors;
    CHECK(hasError(e, 1, "memory_budget_mb", "above the maximum 65536"));
    CHECK(hasError(e, 2, "hot_reload", "not true or false"));
    CHECK(hasError(e, 3, "offset", "not a whole number"));
    CHECK(hasError(e, 4, "quality", "above the maximum 1"));
    CHECK(hasError(e, 5, "fallback", "not one of: bc7 bc5 rgba8"));
    CHECK(hasError(e, 6, "", "unknown key `windw` (did you mean `window`?)"));
    CHECK(hasError(e, 7, "window.width", "below the minimum 64"));
    CHECK(hasError(e, 7, "window.height", "negative"));
    CHECK(hasError(e, 7, "window", "unknown key `depth`"));
    CHECK(hasError(e, 9, "rules[0].format", "not one of"));
    CHECK(hasError(e, 10, "rules[1]", "expected a map"));
    CHECK(hasError(e, 11, "tags", "expected a list"));
    CHECK(hasError(e, 12, "levels[1]", "below the minimum 1"));
    CHECK(hasError(e, 12, "levels[2]", "above the maximum 10"));
    CHECK(hasError(e, 13, "byte", "out of range"));
    CHECK(hasError(e, 14, "tiny", "out of range"));
    CHECK(hasError(e, 15, "source", "expected a single value"));
    CHECK(hasError(e, 16, "", "`source` is given twice"));
    CHECK(e.size() == 18);
    // Every bad value left its default; good ones around it still read.
    const sample::Settings& s = loaded.settings;
    CHECK(s.memory_budget_mb == 512 && s.hot_reload && s.offset == -3 && s.quality == 0.5f);
    CHECK(s.fallback == sample::Format::rgba8 && s.window.width == 1280 && s.window.height == 720);
    CHECK(s.rules.size() == 2 && s.rules[0].match == "x" && s.rules[0].format == sample::Format::bc7);
    CHECK((s.levels == std::vector<std::int32_t>{5, 0, 0}));
    CHECK(s.byte == 200 && s.tiny == -128 && s.source == "assets");
    CHECK(e.list().front().format().starts_with("test.yaml:1:"));
    std::printf("ok    bad values: reported with line and path, defaults kept\n");
}

void syntax() {
    const Loaded loaded = loadText("source: a\nwindow: { width: 3\nrules: [\n");
    CHECK(loaded.errors.size() == 1);
    CHECK(!loaded.errors.empty() && loaded.errors.list()[0].message.starts_with("YAML syntax"));
    CHECK(!loaded.errors.empty() && loaded.errors.list()[0].line >= 2);
    CHECK(loaded.settings == sample::Settings{}); // nothing read from a broken file
    {
        config::Errors ignored;
        CHECK(config::Document::parse("x.yaml", "a: [", ignored).root().is_map());
        CHECK(config::Document::parse("x.yaml", "# only a comment\n", ignored).root().is_map());
        CHECK(ignored.size() == 1);
        CHECK(loadText("~").errors.empty());
    }

    config::Errors errors;
    const config::Document missing = config::Document::load("/nonexistent/config_test.yaml", errors);
    CHECK(errors.size() == 1 && errors.list()[0].message.find("can't read") != std::string::npos);
    CHECK(missing.root().is_map());

    const Loaded top = loadText("- a\n- b\n");
    CHECK(hasError(top.errors, 1, "", "expected a map"));
    std::printf("ok    syntax errors and unreadable files\n");
}

void roundTrip() {
    sample::Settings settings;
    settings.source = "a \"quoted\": path";
    settings.hot_reload = false;
    settings.quality = 0.125f;
    settings.scale = 1e-3;
    settings.tiny = 7;
    settings.byte = 9;
    settings.rules = {{"*.png", sample::Format::bc5}, {"x", sample::Format::rgba8}};
    settings.tags = {"", "two words"};
    settings.levels = {3};
    settings.note = "note";
    settings.second_window = sample::nested::Window{.width = 100};
    const std::string text = config::dump(settings);
    const Loaded back = loadText(text);
    CHECK(back.errors.empty());
    CHECK(back.settings == settings);
    if (!(back.settings == settings)) {
        std::printf("%s%s", text.c_str(), back.errors.format().c_str());
    }
    CHECK(text.find("note") != std::string::npos);
    CHECK(config::dump(sample::Settings{}).find("second_window") == std::string::npos); // unset optional: not written
    std::printf("ok    dump and load back\n");
}

void tables() {
    const config::StructInfo& info = config::structInfo<sample::Settings>();
    CHECK(info.name == "sample::Settings");
    CHECK(info.doc == "The whole test document.");
    CHECK(info.fields.size() == 17);
    const config::FieldInfo& budget = info.fields[2];
    CHECK(budget.name == "memory_budget_mb" && budget.type == "unsigned long" && budget.default_value == "512");
    CHECK(budget.min == 0.0 && budget.max == 65536.0 && budget.unit == "MiB" && !budget.optional);
    CHECK(info.fields[0].doc == "Where load() looks.");
    CHECK(info.fields[15].name == "note" && info.fields[15].optional);
    CHECK(info.fields[11].type == "sequence<Rule>");
    const config::EnumInfo& format = config::enumInfo<sample::Format>();
    CHECK(format.name == "sample::Format" && format.names.size() == 3);
    CHECK(config::name(sample::Format::bc5) == "bc5");
    CHECK(config::fromName<sample::Format>("rgba8") == sample::Format::rgba8);
    CHECK(!config::fromName<sample::Format>("BC7"));
    CHECK(config::structInfo<sample::nested::Window>().name == "sample::nested::Window");
    std::printf("ok    schema tables\n");
}


namespace fs = std::filesystem;

fs::path writeFile(const fs::path& path, std::string_view text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
    return path;
}

// Whether some error's formatted text contains text.
bool mentions(const config::Errors& errors, std::string_view text) {
    for (const config::Error& error : errors.list()) {
        if (error.format().find(text) != std::string::npos) {
            return true;
        }
    }
    std::printf("  no error mentioning `%.*s`; got:\n%s", static_cast<int>(text.size()), text.data(), errors.format().c_str());
    return false;
}

void project(const fs::path& dir) {
    const fs::path file = writeFile(dir / "game.yaml", R"(sample:
  source: base
  memory_budget_mb: 100
  window: { width: 800, title: base }
  tags: [a, b]
other_tool:                 # someone else's section: not an error
  anything: [1, 2]
profiles:
  big:
    sample:
      memory_budget_mb: 2000
      window: { height: 900 }
      tags: [c]
  broken: 3
)");
    {
        const config::Project none;
        CHECK(none.file().empty() && none.errors().empty());
        CHECK(none.section<sample::Settings>("sample") == sample::Settings{});
    }
    {
        const config::Project plain(config::ProjectOptions{.file = file});
        const sample::Settings s = plain.section<sample::Settings>("sample");
        CHECK(plain.errors().empty());
        CHECK(plain.root() == dir);
        CHECK(s.source == "base" && s.memory_budget_mb == 100 && s.window.width == 800 && s.window.height == 720);
        CHECK(s.scale == 2.25); // not in the file: the default
        CHECK(plain.section<sample::Settings>("absent") == sample::Settings{});
    }
    {
        // The profile over the file, --set over both; nested sections merge, lists replace.
        const config::Project layered(config::ProjectOptions{
            .file = file,
            .profile = "big",
            .sets = {"sample.window.title=from set", "sample.tags=[x, y, z]", "sample.hot_reload=false"},
        });
        const sample::Settings s = layered.section<sample::Settings>("sample");
        CHECK(layered.errors().empty());
        CHECK(s.source == "base");               // the file
        CHECK(s.memory_budget_mb == 2000);       // the profile
        CHECK(s.window.width == 800 && s.window.height == 900 && s.window.title == "from set");
        CHECK((s.tags == std::vector<std::string>{"x", "y", "z"}));
        CHECK(!s.hot_reload);
    }
    {
        const config::Project unknown(config::ProjectOptions{.file = file, .profile = "huge"});
        CHECK(mentions(unknown.errors(), "no profile `huge`"));
        CHECK(mentions(unknown.errors(), "(it has: big broken)"));
        CHECK(unknown.section<sample::Settings>("sample").memory_budget_mb == 100); // the file still reads
        const config::Project broken(config::ProjectOptions{.file = file, .profile = "broken"});
        CHECK(mentions(broken.errors(), "game.yaml:14:3: profiles.broken: a profile is a map of sections"));
    }
    {
        const config::Project sets(config::ProjectOptions{.sets = {"sample.memory_budget_mb=99999", "sample", "sample.=1", "sample.nope=1"}});
        const sample::Settings s = sets.section<sample::Settings>("sample");
        CHECK(mentions(sets.errors(), "--set sample.memory_budget_mb=99999: sample.memory_budget_mb: `99999` is above the maximum 65536"));
        CHECK(mentions(sets.errors(), "--set sample: expected key.path=value"));
        CHECK(mentions(sets.errors(), "--set sample.=1: expected key.path=value"));
        CHECK(mentions(sets.errors(), "--set sample.nope=1: sample: unknown key `nope`"));
        CHECK(s.memory_budget_mb == 512);
        CHECK(sets.errors().size() == 4);
        (void)sets.section<sample::Settings>("sample"); // read again: the same errors, not twice
        CHECK(sets.errors().size() == 4);
    }
    {
        const fs::path bad = writeFile(dir / "bad.yaml", "sample:\n  windw: 1\n");
        const config::Project typo(config::ProjectOptions{.file = bad});
        (void)typo.section<sample::Settings>("sample");
        CHECK(mentions(typo.errors(), "bad.yaml:2:3: sample: unknown key `windw` (did you mean `window`?)"));
        const config::Project missing(config::ProjectOptions{.file = dir / "nope.yaml"});
        CHECK(mentions(missing.errors(), "can't read the file"));
        const config::Project list(config::ProjectOptions{.file = writeFile(dir / "list.yaml", "- a\n")});
        CHECK(mentions(list.errors(), "a project file is a map of sections"));
    }
    std::printf("ok    project: file, profile and --set layered; errors once each\n");
}

void arguments(const fs::path& dir) {
    const fs::path baked = writeFile(dir / "baked.yaml", "");
    std::vector<std::string> words = {"exe", "--models", "3", "--project", "p.yaml", "--profile", "big", "--set", "a.b=1",
                                      "--fast", "--set", "c.d=2"};
    std::vector<char*> argv;
    for (std::string& word : words) {
        argv.push_back(word.data());
    }
    ::unsetenv("GAMEENGINE_PROFILE");
    const config::ProjectArguments parsed = config::Project::parseArguments(static_cast<int>(argv.size()), argv.data(), baked);
    CHECK(parsed.errors.empty());
    CHECK(parsed.options.file == "p.yaml" && parsed.options.profile == "big");
    CHECK((parsed.options.sets == std::vector<std::string>{"a.b=1", "c.d=2"}));
    CHECK(parsed.rest.size() == 5 && parsed.rest.back() == nullptr);
    CHECK(parsed.rest.size() == 5 && std::string_view(parsed.rest[0]) == "exe" && std::string_view(parsed.rest[1]) == "--models" &&
          std::string_view(parsed.rest[2]) == "3" && std::string_view(parsed.rest[3]) == "--fast");

    // Without --project: the baked path, unless a file of that name sits next to the executable.
    char* only[] = {words[0].data()};
    CHECK(config::Project::parseArguments(1, only, baked).options.file == baked);
    CHECK(config::Project::parseArguments(1, only, {}).options.file.empty());
    const fs::path beside = fs::read_symlink("/proc/self/exe").parent_path() / ("config_test_beside_" + std::to_string(::getpid()) + ".yaml");
    writeFile(beside, "");
    CHECK(config::Project::parseArguments(1, only, dir / beside.filename()).options.file == beside);
    fs::remove(beside);

    ::setenv("GAMEENGINE_PROFILE", "from_env", 1);
    CHECK(config::Project::parseArguments(1, only, {}).options.profile == "from_env");
    char* with_flag[] = {words[0].data(), words[5].data(), words[6].data()};
    CHECK(config::Project::parseArguments(3, with_flag, {}).options.profile == "big"); // the flag wins
    ::unsetenv("GAMEENGINE_PROFILE");

    char* dangling[] = {words[0].data(), words[3].data()};
    CHECK(mentions(config::Project::parseArguments(2, dangling, {}).errors, "--project needs a value"));
    std::printf("ok    command line: project flags taken out, the file found\n");
}

void engineSections() {
    // An empty assets: section is exactly LibraryConfig's defaults: engine.idl and the struct agree.
    const auto made = assets::libraryConfig(engine::Assets{}, "");
    CHECK(made.has_value());
    const assets::LibraryConfig fromSection = made.value_or(assets::LibraryConfig{});
    const assets::LibraryConfig defaults;
    CHECK(fromSection.names.layout().cooked_name == defaults.names.layout().cooked_name);
    CHECK(fromSection.names.layout().cooked_root == std::filesystem::absolute(defaults.names.layout().cooked_root));
    CHECK(fromSection.names.layout().source_root == std::filesystem::absolute("assets")); // the section's default source, made absolute
    CHECK(fromSection.threading == defaults.threading && fromSection.worker_threads == defaults.worker_threads);
    CHECK(fromSection.upload_ms == defaults.upload_ms && fromSection.upload_bytes == defaults.upload_bytes);
    CHECK(fromSection.memory_budget == defaults.memory_budget && fromSection.evict_bytes == defaults.evict_bytes);
    CHECK(fromSection.evict_assets == defaults.evict_assets && fromSection.decoded_budget == defaults.decoded_budget);
    CHECK(fromSection.hot_reload == defaults.hot_reload && fromSection.hot_reload_interval == defaults.hot_reload_interval);

    const config::Project project(config::ProjectOptions{.sets = {"assets.threading=own_thread", "assets.memory_budget_mb=64", "assets.upload_ms=1.5"}});
    const assets::LibraryConfig set = assets::libraryConfig(project);
    CHECK(project.errors().empty());
    CHECK(set.threading == assets::Threading::OwnThread && set.memory_budget == usize{64} << 20 && set.upload_ms == 1.5f);
    CHECK(config::structInfo<engine::Assets>().fields.size() == 14);
    CHECK(fromSection.mode == defaults.mode);

    // An unusable cooked-name pattern: reported against the project, and the default naming used.
    const config::Project bad(config::ProjectOptions{.sets = {"assets.cooked.name='{path}.ktx2'"}});
    const assets::LibraryConfig fallback = assets::libraryConfig(bad);
    CHECK(mentions(bad.errors(), "assets.cooked.name: must contain {variant}"));
    CHECK(fallback.names.layout().cooked_name == "{path}@{variant}.ktx2");
    std::printf("ok    engine sections: assets: -> assets::LibraryConfig\n");
}
// The section registry (engine.idl's Sections, registered by generated code), a project's
// profiles, and the check for top-level keys no schema defines.
void sections(const fs::path& dir) {
    std::vector<std::string_view> names;
    for (const config::SectionInfo& section : config::sections()) {
        names.push_back(section.name);
    }
    CHECK((names == std::vector<std::string_view>{"assets", "cook", "package"}));
    CHECK(config::sections().size() == 3 && config::sections()[1].type == &config::structInfo<engine::Cook>());
    CHECK(config::duplicateSections().empty());

    const fs::path file = writeFile(dir / "sections.yaml", R"(assets: {}
bogus: 1
profiles:
  first: { other: 2 }
  second: { assets: { hot_reload: true } }
)");
    const config::Project base(config::ProjectOptions{.file = file});
    CHECK((base.profiles() == std::vector<std::string>{"first", "second"}));
    base.checkSectionNames(names);
    CHECK(base.errors().list().size() == 1 && mentions(base.errors(), "no schema in this program defines a section `bogus`"));
    const config::Project first(config::ProjectOptions{.file = file, .profile = "first", .sets = {"third.x=1"}});
    first.checkSectionNames(names);
    CHECK(first.errors().list().size() == 3 && mentions(first.errors(), "`other`") && mentions(first.errors(), "`third`"));
    for (const config::SectionInfo& section : config::sections()) {
        section.read(first); // reads each the way project.section<T>() does: no errors here
    }
    CHECK(first.errors().list().size() == 3);

    // A second schema declaring a known name: kept out, and listed.
    // write(): the merged section, every key, read back the same.
    {
        const config::Project second(config::ProjectOptions{.file = file, .profile = "second"}); // hot_reload: true
        ryml::Tree tree;
        config::sections()[0].write(second, tree.rootref());
        config::Errors errors;
        const config::Document written = config::Document::parse("written", ryml::emitrs_yaml<std::string>(tree), errors);
        engine::Assets back;
        config::load(written, back, errors);
        CHECK(errors.empty() && back == second.section<engine::Assets>("assets") && back.hot_reload);
    }
    config::registerSection({"assets", &config::structInfo<engine::Cook>(), nullptr, nullptr});
    CHECK(config::sections().size() == 3 && config::duplicateSections().size() == 1);
    std::printf("ok    sections: the registry, profiles, unknown sections\n");
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2) { // config_test file.yaml: what's wrong with it, against config_test.idl
        config::Errors errors;
        sample::Settings settings;
        config::load(config::Document::load(argv[1], errors), settings, errors);
        std::printf("%s", errors.empty() ? "no errors\n" : errors.format().c_str());
        return errors.empty() ? 0 : 1;
    }
    // config::Project logs each error it finds; this test makes dozens on purpose. LOG_LEVEL=ERROR
    // shows them.
    ::setenv("LOG_LEVEL", "FATAL", /*overwrite=*/0);
    initLog(64 * 1024);
    defaults();
    good();
    bad();
    syntax();
    roundTrip();
    tables();
    const fs::path dir = fs::temp_directory_path() / ("config_test_" + std::to_string(::getpid()));
    project(dir);
    arguments(dir);
    engineSections();
    sections(dir);
    fs::remove_all(dir);
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
