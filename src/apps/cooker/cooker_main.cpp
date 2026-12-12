// The cooker: turns source assets into cooked ones. See src/apps/cooker/AGENTS.md.
//
//   ./run cooker [--root <dir>] [--out <dir>] [--select <file>]   the window (see cooker.hpp)
//   ./run cooker --cook [<dir>] [options]  headless: cook every image under <dir>, no window
//       <dir>               default: the project's assets.source
//       --out <dir>         where cooked files go (default: the project's assets.cooked.dir)
//       --project <file>    whose assets: section names the cooked files (see
//                           src/engine/docs/assets/asset_names.html); without one, .cooked/
//                           mirroring <dir>, <path>@<srgb|linear>.ktx2
//       --format <f>        BC7 (default), BC5, BC4, RGBA8
//       --quality <q>       fast, normal (default), high
//       --color <c>         srgb (default), linear
//       --encoder <e>       bc7enc_rdo (default)
//       --threads <n>       cook n files at a time (default: one per hardware thread)

#define RLOG_IMPLEMENTATION
#include <rlog.h>

#include <apps/cooker/cook/cook.hpp>
#include <apps/cooker/cooker.hpp>

#include <engine/app/cli_parser.hpp>
#include <engine/assets/asset_library.hpp>
#include <engine/config/project.hpp>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

// The index of `value` in `names`, as Enum; nullopt (after printing the choices) if it isn't one.
template <typename Enum>
std::optional<Enum> parseChoice(const char* option, const std::string& value, std::span<const std::string_view> names) {
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == value) {
            return static_cast<Enum>(i);
        }
    }
    std::fprintf(stderr, "cooker: unknown --%s %s (one of:", option, value.c_str());
    for (const std::string_view name : names) {
        std::fprintf(stderr, " %.*s", static_cast<int>(name.size()), name.data());
    }
    std::fprintf(stderr, ")\n");
    return std::nullopt;
}

// --cook: no window, no GPU. Exit code 0 when every file cooked, 1 otherwise.
int cookHeadless(int argc, char** argv) {
    config::ProjectArguments arguments = config::Project::parseArguments(argc, argv, {});
    if (!arguments.errors.empty()) {
        std::fprintf(stderr, "%s", arguments.errors.format().c_str());
        return 2;
    }
    const config::Project project(arguments.options);
    if (!project.errors().empty()) {
        std::fprintf(stderr, "%s", project.errors().format().c_str());
        return 2;
    }
    // A bare --cook (no directory after it) cooks the project's assets.source: give it "".
    std::vector<char*> args(arguments.rest.begin(), arguments.rest.end() - 1);
    static char empty[] = "";
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (std::strcmp(args[i], "--cook") == 0 && (i + 1 == args.size() || std::strncmp(args[i + 1], "--", 2) == 0)) {
            args.insert(args.begin() + static_cast<std::ptrdiff_t>(i) + 1, empty);
        }
    }
    app::CliParser cli{static_cast<int>(args.size()), args.data()};
    cli.defineArg<std::string>("cook");
    cli.defineArg<std::string>("out");
    cli.defineArg<std::string>("format");
    cli.defineArg<std::string>("quality");
    cli.defineArg<std::string>("color");
    cli.defineArg<std::string>("encoder");
    cli.defineArg<u32>("threads");
    cli.parse();

    cooker::CookSettings settings;
    const auto choice = [&]<typename Enum>(const char* option, Enum& field, std::span<const std::string_view> names) {
        if (const auto value = cli.arg<std::string>(option)) {
            const auto parsed = parseChoice<Enum>(option, *value, names);
            if (!parsed) {
                return false;
            }
            field = *parsed;
        }
        return true;
    };
    if (!choice("format", settings.format, cooker::kTextureFormatNames) || !choice("quality", settings.quality, cooker::kCookQualityNames) ||
        !choice("color", settings.color_space, cooker::kColorSpaceNames) || !choice("encoder", settings.encoder, cooker::kEncoderNames)) {
        return 2;
    }
    if (const auto format = cooker::cook::cookedFormat(settings); !format) {
        std::fprintf(stderr, "cooker: %s\n", format.error().c_str());
        return 2;
    }

    // The naming: the project's, if there is one; --cook <dir> and --out override its directories.
    assets::AssetNames::Layout layout;
    if (!project.file().empty()) {
        layout = assets::libraryConfig(project).names.layout();
        if (!project.errors().empty()) {
            std::fprintf(stderr, "%s", project.errors().format().c_str());
            return 2;
        }
    }
    if (const auto dir = cli.arg<std::string>("cook"); dir && !dir->empty()) {
        layout.source_root = *dir;
    }
    if (const auto out = cli.arg<std::string>("out")) {
        layout.cooked_root = *out;
    }
    const std::filesystem::path& root = layout.source_root;
    if (!std::filesystem::is_directory(root.empty() ? std::filesystem::path(".") : root)) {
        std::fprintf(stderr, "cooker: --cook %s is not a directory\n", root.string().c_str());
        return 2;
    }
    const assets::AssetNames names = *assets::AssetNames::make(layout);
    const std::filesystem::path& out = layout.cooked_root;

    const auto start = std::chrono::steady_clock::now();
    const cooker::cook::CookSummary summary = cooker::cook::cookDirectory(names, settings, cli.arg<u32>("threads").value_or(0));
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    u64 source_bytes = 0;
    u64 output_bytes = 0;
    for (const auto& file : summary.cooked) {
        std::printf("cooked %s -> %s\n", file.source.string().c_str(), file.output.string().c_str());
        source_bytes += file.source_bytes;
        output_bytes += file.output_bytes;
    }
    for (const auto& [source, error] : summary.failed) {
        std::fprintf(stderr, "FAILED %s: %s\n", source.string().c_str(), error.c_str());
    }
    std::printf("cooker: %zu cooked, %zu failed, in %.2f s (%.1f MB of sources -> %.1f MB cooked) into %s\n", summary.cooked.size(), summary.failed.size(), seconds, static_cast<double>(source_bytes) / 1e6, static_cast<double>(output_bytes) / 1e6, out.string().c_str());
    return summary.failed.empty() ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    initLog(1024 * 1024);
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--cook") == 0) {
            return cookHeadless(argc, argv);
        }
    }
    app::Application<cooker::Cooker> app{{.width = 1600, .height = 900, .title = "Cooker", .pacing = cooker::Cooker::kPacing}, argc, argv};
    app.run();
    return 0;
}
