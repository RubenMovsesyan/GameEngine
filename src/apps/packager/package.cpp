#include <apps/packager/package.hpp>

#include <libs/cook/pack_writer.hpp>
#include <libs/cook/plan.hpp>

#include <engine/config/sections.hpp>
#include <idl/engine.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace packager {

namespace {

namespace fs = std::filesystem;

constexpr std::size_t kListed = 20;

// `inner` is `outer` or inside it.
bool within(const fs::path& inner, const fs::path& outer) {
    const fs::path relative = inner.lexically_relative(outer);
    return !relative.empty() && *relative.begin() != "..";
}

std::string shown(const fs::path& path) {
    std::error_code error;
    const fs::path relative = fs::relative(path, fs::current_path(error), error);
    return (!error && !relative.empty() && !relative.string().starts_with("..")) ? relative.string() : path.string();
}

// One file going into a pack.
struct Packed {
        std::string asset;   // the asset name the pack rules match: the source's
        cook::PackInput input; // its entry name and file
};

// Every file a packaged game can load: each source image as its cooked files, everything else
// under assets.source as it is. Skips hidden directories, the cooked tree and the package
// itself when they're under the source root, and cooked files next to their sources.
std::expected<std::vector<Packed>, std::string> collect(const assets::AssetNames& names, const cook::CookPlan& plan, const fs::path& output) {
    const fs::path& source_root = names.layout().source_root;
    const fs::path& cooked_root = names.layout().cooked_root;
    std::multimap<fs::path, const cook::PlannedFile*> cooked; // name -> its cooked files
    std::set<fs::path> outputs;
    for (const cook::PlannedFile& file : plan.files) {
        if (!file.current()) {
            return std::unexpected(file.name.string() + ": its cooked file isn't current (" + file.reason + ")");
        }
        cooked.emplace(file.name, &file);
        outputs.insert(file.output);
    }
    if (!plan.failed.empty()) {
        return std::unexpected(plan.failed.front().first.string() + ": " + plan.failed.front().second);
    }
    std::vector<Packed> out;
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(source_root, fs::directory_options::skip_permission_denied, error); !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        const fs::path& path = it->path();
        if (it->is_directory(error)) {
            const bool cooked_tree = cooked_root != source_root && path == cooked_root;
            if (path.filename().string().starts_with(".") || cooked_tree || path == output) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!it->is_regular_file(error) || outputs.contains(path)) {
            continue;
        }
        const fs::path name = path.lexically_relative(source_root);
        if (cook::isSourceImage(path)) {
            for (auto [first, last] = cooked.equal_range(name); first != last; ++first) {
                const cook::PlannedFile& file = *first->second;
                out.push_back({name.generic_string(), {file.output.lexically_relative(cooked_root).generic_string(), file.output}});
            }
        } else {
            out.push_back({name.generic_string(), {name.generic_string(), path}});
        }
    }
    if (error) {
        return std::unexpected("can't list " + source_root.string() + ": " + error.message());
    }
    return out;
}

// The project file the packaged game reads: every section as this profile has it, merged, with
// no profiles; assets set to read the packs next to it.
std::string mergedProject(const config::Project& project) {
    ryml::Tree tree;
    ryml::NodeRef root = tree.rootref();
    root.set_map();
    for (const config::SectionInfo& section : config::sections()) {
        ryml::NodeRef node = config::appendChild(root, section.name);
        if (section.name == "assets") {
            engine::Assets assets = project.section<engine::Assets>("assets");
            assets.mode = engine::AssetMode::packed;
            assets.packs = "packs";
            assets.source = "assets"; // there are none: names only need a root to be relative to
            assets.cooked.dir = "assets";
            assets.hot_reload = false; // nothing on disk to watch
            config::write(node, assets);
        } else {
            section.write(project, node);
        }
    }
    std::string text = "# Written by the packager from " + project.file().filename().string() +
                       (project.profile().empty() ? std::string() : ", profile " + project.profile()) +
                       ": every section merged, no profiles. Edit the original, not this.\n";
    return text + ryml::emitrs_yaml<std::string>(tree);
}

} // namespace

assets::AssetNames assetNames(const config::Project& project) {
    const engine::Assets section = project.section<engine::Assets>("assets");
    auto names = assets::AssetNames::fromSection(section, project.root());
    if (names) {
        return std::move(*names);
    }
    project.report("assets.cooked.name", names.error());
    engine::Assets fallback = section;
    fallback.cooked.name = engine::CookedFiles{}.name;
    return *assets::AssetNames::fromSection(fallback, project.root());
}

int package(const config::ProjectOptions& options, const PackageOptions& package) {
    const config::Project project(options);
    const assets::AssetNames names = assetNames(project);
    const engine::Package settings = project.section<engine::Package>("package");
    if (!project.errors().empty()) {
        std::fprintf(stderr, "packager: %s has errors:\n%s", shown(options.file).c_str(), project.errors().format().c_str());
        return 2;
    }

    // Where: package.output, {profile} filled in, from the project's directory; or --output.
    fs::path output = package.output;
    if (output.empty()) {
        std::string pattern = settings.output;
        const std::string profile = project.profile().empty() ? "default" : project.profile();
        for (std::size_t at = pattern.find("{profile}"); at != std::string::npos; at = pattern.find("{profile}", at + profile.size())) {
            pattern.replace(at, 9, profile);
        }
        output = project.root() / pattern;
    }
    std::error_code error;
    output = fs::absolute(output, error).lexically_normal();
    const fs::path project_root = fs::absolute(project.root(), error).lexically_normal();
    if (within(project_root, output) || within(names.layout().source_root, output)) {
        std::fprintf(stderr, "packager: the package directory %s holds the project or its sources; pick another (package.output)\n", output.string().c_str());
        return 2;
    }

    const cook::CookPlan plan = cook::planCook(names, project.section<engine::Cook>("cook"));
    const auto files = collect(names, plan, output);
    if (!files) {
        std::fprintf(stderr, "packager: can't package: %s\n", files.error().c_str());
        return 1;
    }

    // Each asset into the first pack that includes it and doesn't exclude it.
    std::vector<engine::Pack> packs = settings.packs;
    if (packs.empty()) {
        packs.push_back({.name = "base", .include = {"**"}, .exclude = {}});
    }
    std::set<std::string> pack_names;
    for (const engine::Pack& pack : packs) {
        if (pack.name.empty() || pack.name.find('/') != std::string::npos || !pack_names.insert(pack.name).second) {
            std::fprintf(stderr, "packager: package.packs: `%s` is empty, has a '/', or is there twice\n", pack.name.c_str());
            return 2;
        }
    }
    std::vector<std::vector<cook::PackInput>> inputs(packs.size());
    std::vector<std::string> left_out;
    for (const Packed& file : *files) {
        const auto matches = [&](const std::vector<std::string>& globs) { return std::ranges::any_of(globs, [&](const std::string& glob) { return cook::matchName(glob, file.asset); }); };
        const auto pack = std::ranges::find_if(packs, [&](const engine::Pack& p) { return matches(p.include) && !matches(p.exclude); });
        if (pack == packs.end()) {
            left_out.push_back(file.input.name);
        } else {
            inputs[static_cast<std::size_t>(pack - packs.begin())].push_back(file.input);
        }
    }

    const fs::path pack_dir = output / "packs";
    fs::create_directories(pack_dir, error);
    std::printf("package: %s\n", shown(output).c_str());
    for (std::size_t i = 0; i < packs.size(); ++i) {
        const fs::path file = pack_dir / (packs[i].name + ".pack");
        const auto written = cook::writePack(file, std::move(inputs[i]));
        if (!written) {
            std::fprintf(stderr, "packager: %s\n", written.error().c_str());
            return 1;
        }
        std::printf("  packs/%s.pack: %zu entries, %.1f MB\n", packs[i].name.c_str(), written->entries, static_cast<double>(written->bytes) / 1e6);
    }
    // A pack from an earlier package that package.packs no longer names would still be read.
    for (const auto& item : fs::directory_iterator(pack_dir, error)) {
        if (item.path().extension() == ".pack" && !pack_names.contains(item.path().stem().string())) {
            fs::remove(item.path(), error);
            std::printf("  removed packs/%s, no longer in package.packs\n", item.path().filename().string().c_str());
        }
    }
    if (!left_out.empty()) {
        std::printf("  %zu file%s in no pack (package.packs includes none of them):\n", left_out.size(), left_out.size() == 1 ? "" : "s");
        for (std::size_t i = 0; i < left_out.size() && i < kListed; ++i) {
            std::printf("    %s\n", left_out[i].c_str());
        }
    }

    const fs::path project_out = output / project.file().filename();
    {
        std::ofstream out(project_out, std::ios::trunc);
        out << mergedProject(project);
        if (!out) {
            std::fprintf(stderr, "packager: can't write %s\n", project_out.string().c_str());
            return 1;
        }
    }
    std::printf("  %s: the project, merged%s, assets.mode packed\n", project_out.filename().string().c_str(), project.profile().empty() ? "" : (" for " + project.profile()).c_str());

    if (!package.game.empty()) {
        const fs::path game_out = output / package.game.filename();
        fs::copy_file(package.game, game_out, fs::copy_options::overwrite_existing, error);
        if (error) {
            std::fprintf(stderr, "packager: can't copy %s: %s\n", package.game.string().c_str(), error.message().c_str());
            return 1;
        }
        std::printf("  %s: the game\n", game_out.filename().string().c_str());
    }
    return 0;
}

} // namespace packager
