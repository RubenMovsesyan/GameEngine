// Headless checks of config schemas: tools/idl/gen_cpp.py's code for config_test.idl, read
// through src/engine/config/. Defaults, good YAML, missing keys, every kind of bad value (each
// reported with its line and key path, and leaving the default), YAML syntax errors, writing
// and reading back, and the schema tables.
//   ./run config_test              exits non-zero if anything fails
//   ./run config_test file.yaml    prints what's wrong with file.yaml, read as config_test.idl

#define RLOG_IMPLEMENTATION // the engine logs through devtools' rlog: one program, one implementation
#include <rlog.h>

#include <engine/config/schema.hpp>
#include <idl/config_test.hpp>

#include <cstdio>
#include <string>
#include <string_view>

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

} // namespace

int main(int argc, char** argv) {
    if (argc == 2) { // config_test file.yaml: what's wrong with it, against config_test.idl
        config::Errors errors;
        sample::Settings settings;
        config::load(config::Document::load(argv[1], errors), settings, errors);
        std::printf("%s", errors.empty() ? "no errors\n" : errors.format().c_str());
        return errors.empty() ? 0 : 1;
    }
    initLog(64 * 1024);
    defaults();
    good();
    bad();
    syntax();
    roundTrip();
    tables();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
