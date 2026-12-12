// The packager: cooks a project's assets the way its cook: section says, only what's out of
// date, and checks the project file. Headless: no window, no GPU. See src/apps/packager/AGENTS.md.
//
//   packager check --project <file> [--profile <name>] [--set key=value]...
//       reads every section this build knows (the engine's; a game's build adds the game's) in
//       every profile -- or only --profile's -- and lists what `cook` would cook
//   packager cook --project <file> [--profile <name>] [--set key=value]... [--threads <n>]
//       cooks every source texture whose cooked file is missing or out of date
//   packager package --project <file> [--profile <name>] [--set key=value]... [--game <binary>]
//                    [--output <dir>] [--threads <n>]
//       cooks, then lays out package.output: the packs, the game, the merged project file
//
// Exit codes: 0 all good; 1 a file failed to cook, or the project has errors (check);
// 2 a bad command line, or a project too broken to cook from.

#define RLOG_IMPLEMENTATION
#include <rlog.h>

#include <apps/packager/package.hpp>
#include <libs/cook/plan.hpp>

#include <engine/assets/asset_names.hpp>
#include <engine/config/project.hpp>
#include <engine/config/sections.hpp>
#include <idl/engine.hpp>

#include <chrono>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace {

constexpr std::size_t kListed = 20; // files listed by name before "... and N more"

int usage(const char* message = nullptr) {
    if (message != nullptr) {
        std::fprintf(stderr, "packager: %s\n", message);
    }
    std::fprintf(stderr,
                 "usage: packager check --project <file> [--profile <name>] [--set key=value]...\n"
                 "       packager cook  --project <file> [--profile <name>] [--set key=value]... [--threads <n>]\n"
                 "       packager package --project <file> [--profile <name>] [--set key=value]... [--game <binary>] [--output <dir>] [--threads <n>]\n");
    return 2;
}

// A path as the user would type it: relative to the working directory when it's under it.
std::string shown(const std::filesystem::path& path) {
    std::error_code error;
    const std::filesystem::path relative = std::filesystem::relative(path, std::filesystem::current_path(error), error);
    return (!error && !relative.empty() && !relative.string().starts_with("..")) ? relative.string() : path.string();
}

// Prints the errors not printed before (a base-file error shows up in every profile).
bool printErrors(const config::Errors& errors, std::set<std::string>& printed, std::FILE* out) {
    for (const config::Error& error : errors.list()) {
        const std::string text = error.format();
        if (printed.insert(text).second) {
            std::fprintf(out, "  %s\n", text.c_str());
        }
    }
    return !errors.empty();
}

// Reads every section this program knows, so each one's errors land in project.errors(), and
// reports top-level keys none of them is.
void readEverySection(const config::Project& project) {
    std::vector<std::string_view> names;
    for (const config::SectionInfo& section : config::sections()) {
        section.read(project);
        names.push_back(section.name);
    }
    project.checkSectionNames(names);
    (void)packager::assetNames(project); // beyond the types: assets.cooked.name's pattern
}

void printPlan(const cook::CookPlan& plan) {
    std::set<std::filesystem::path> sources;
    for (const cook::PlannedFile& file : plan.files) {
        sources.insert(file.name);
    }
    const auto plural = [](std::size_t n) { return n == 1 ? "" : "s"; };
    std::printf("cook: %zu source texture%s -> %zu cooked file%s: %zu current, %zu to cook", sources.size(), plural(sources.size()), plan.files.size(), plural(plan.files.size()),
                plan.files.size() - plan.stale(), plan.stale());
    std::printf(plan.failed.empty() ? "\n" : ", %zu can't be cooked\n", plan.failed.size());
    std::size_t listed = 0;
    for (const cook::PlannedFile& file : plan.files) {
        if (!file.current() && listed++ < kListed) {
            std::printf("  %s -> %s: %s\n", file.name.string().c_str(), shown(file.output).c_str(), file.reason.c_str());
        }
    }
    if (listed > kListed) {
        std::printf("  ... and %zu more\n", listed - kListed);
    }
    for (const auto& [name, why] : plan.failed) {
        std::printf("  %s: %s\n", name.string().c_str(), why.c_str());
    }
}

int check(const config::ProjectOptions& options) {
    bool failed = false;
    std::set<std::string> printed;
    for (const config::SectionInfo& duplicate : config::duplicateSections()) {
        std::printf("packager: two schemas define a section `%.*s` (%.*s, and another); each would read it differently\n", static_cast<int>(duplicate.name.size()),
                    duplicate.name.data(), static_cast<int>(duplicate.type->name.size()), duplicate.type->name.data());
        failed = true;
    }
    std::printf("project: %s\nsections:", shown(options.file).c_str());
    for (const config::SectionInfo& section : config::sections()) {
        std::printf(" %.*s (%.*s)", static_cast<int>(section.name.size()), section.name.data(), static_cast<int>(section.type->name.size()), section.type->name.data());
    }
    std::printf("\n");

    // Each profile is checked (only --profile's, when given): a profile's mistake should show
    // up before someone runs it.
    std::vector<std::string> profiles = {options.profile};
    if (options.profile.empty()) {
        const config::Project base(options);
        const std::vector<std::string> defined = base.profiles();
        profiles.insert(profiles.end(), defined.begin(), defined.end());
    }
    for (const std::string& profile : profiles) {
        config::ProjectOptions each = options;
        each.profile = profile;
        const config::Project project(each);
        readEverySection(project);
        const std::string label = profile.empty() ? "(no profile)" : "profile " + profile;
        if (project.errors().empty()) {
            std::printf("%s: ok\n", label.c_str());
        } else {
            std::printf("%s: %zu error%s\n", label.c_str(), project.errors().list().size(), project.errors().list().size() == 1 ? "" : "s");
            printErrors(project.errors(), printed, stdout);
            failed = true;
        }
    }

    const config::Project project(options);
    const assets::AssetNames names = packager::assetNames(project);
    if (!project.errors().empty()) {
        return 1; // already printed above
    }
    const cook::CookPlan plan = cook::planCook(names, project.section<engine::Cook>("cook"));
    printPlan(plan);
    return failed || !plan.failed.empty() ? 1 : 0;
}

int cookCommand(const config::ProjectOptions& options, std::optional<unsigned> threads) {
    const config::Project project(options);
    const assets::AssetNames names = packager::assetNames(project);
    const engine::Cook settings = project.section<engine::Cook>("cook");
    if (!project.errors().empty()) {
        std::fprintf(stderr, "packager: %s has errors:\n", shown(options.file).c_str());
        std::set<std::string> printed;
        printErrors(project.errors(), printed, stderr);
        return 2;
    }
    const auto start = std::chrono::steady_clock::now();
    const cook::CookPlan plan = cook::planCook(names, settings);
    printPlan(plan);

    const bool tty = isatty(fileno(stdout)) != 0;
    const cook::CookSummary summary = cook::cookPlan(plan, threads.value_or(settings.threads), [&](std::size_t done, std::size_t total) {
        if (tty) {
            std::printf("\r  %zu / %zu", done, total);
            std::fflush(stdout);
        }
    });
    if (tty && plan.stale() > 0) {
        std::printf("\n");
    }
    u64 source_bytes = 0;
    u64 output_bytes = 0;
    for (const cook::CookedFile& file : summary.cooked) {
        source_bytes += file.source_bytes;
        output_bytes += file.output_bytes;
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("packager: cooked %zu, %zu current, %zu failed, in %.2f s (%.1f MB of sources -> %.1f MB) into %s\n", summary.cooked.size(), plan.files.size() - plan.stale(),
                summary.failed.size(), seconds, static_cast<double>(source_bytes) / 1e6, static_cast<double>(output_bytes) / 1e6, shown(names.layout().cooked_root).c_str());
    for (const auto& [name, why] : summary.failed) {
        if (std::ranges::find(plan.failed, std::pair{name, why}) == plan.failed.end()) { // the plan's are listed above
            std::fprintf(stderr, "  failed: %s: %s\n", name.string().c_str(), why.c_str());
        }
    }
    return summary.failed.empty() ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    initLog(64 * 1024);
    const config::ProjectArguments arguments = config::Project::parseArguments(argc, argv, {});
    if (!arguments.errors.empty()) {
        std::fprintf(stderr, "%s", arguments.errors.format().c_str());
        return usage();
    }
    config::ProjectOptions options = arguments.options;
    options.log = false; // the packager prints them, once each
    const std::vector<char*>& rest = arguments.rest; // argv[0], ..., nullptr
    if (rest.size() < 3) {
        return usage();
    }
    const std::string_view command = rest[1];
    std::optional<unsigned> threads;
    packager::PackageOptions package;
    for (std::size_t i = 2; i + 1 < rest.size(); ++i) {
        const std::string_view arg = rest[i];
        if ((arg == "--game" || arg == "--output") && command == "package" && i + 2 < rest.size()) {
            (arg == "--game" ? package.game : package.output) = rest[++i];
        } else if (arg == "--threads" && command != "check" && i + 2 < rest.size()) {
            const std::string_view value = rest[++i];
            unsigned parsed = 0;
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
            if (error != std::errc() || end != value.data() + value.size()) {
                return usage("--threads takes a whole number");
            }
            threads = parsed;
        } else {
            return usage(("unknown argument " + std::string(arg)).c_str());
        }
    }
    if (command != "check" && command != "cook" && command != "package") {
        return usage(("unknown command " + std::string(command)).c_str());
    }
    if (options.file.empty()) {
        return usage("no project: --project <file>");
    }
    if (command == "package") {
        // Cook first, as `cook` does; a file that fails to cook stops the package.
        if (const int cooked = cookCommand(options, threads); cooked != 0) {
            return cooked;
        }
        return packager::package(options, package);
    }
    return command == "check" ? check(options) : cookCommand(options, threads);
}
