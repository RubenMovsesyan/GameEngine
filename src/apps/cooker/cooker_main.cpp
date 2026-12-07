// The cooker: turns source assets into cooked ones. See src/apps/cooker/AGENTS.md.
//
//   ./run cooker [--root <dir>] [--out <dir>] [--select <file>]   the window (see cooker.hpp)
//   ./run cooker --cook <dir> [options]  headless: cook every image under <dir>, no window
//       --out <dir>         where cooked files go (default .cooked)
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

#include <chrono>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>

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
    app::CliParser cli{argc, argv};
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

    const std::filesystem::path root = *cli.arg<std::string>("cook");
    const std::filesystem::path out = cli.arg<std::string>("out").value_or(".cooked");
    if (!std::filesystem::is_directory(root)) {
        std::fprintf(stderr, "cooker: --cook %s is not a directory\n", root.string().c_str());
        return 2;
    }

    const auto start = std::chrono::steady_clock::now();
    const cooker::cook::CookSummary summary = cooker::cook::cookDirectory(root, out, settings, cli.arg<u32>("threads").value_or(0));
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
