#include <libs/cook/plan.hpp>

#include <engine/assets/cooked.hpp>
#include <engine/assets/ktx2.hpp>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <thread>

namespace cook {

namespace {

// engine.idl's enums list their values in the same order as cook's.
static_assert(static_cast<int>(engine::TextureFormat::bc7) == static_cast<int>(TextureFormat::BC7));
static_assert(static_cast<int>(engine::TextureFormat::bc5) == static_cast<int>(TextureFormat::BC5));
static_assert(static_cast<int>(engine::TextureFormat::bc4) == static_cast<int>(TextureFormat::BC4));
static_assert(static_cast<int>(engine::TextureFormat::rgba8) == static_cast<int>(TextureFormat::RGBA8));
static_assert(static_cast<int>(engine::CookQuality::fast) == static_cast<int>(CookQuality::Fast));
static_assert(static_cast<int>(engine::CookQuality::normal) == static_cast<int>(CookQuality::Normal));
static_assert(static_cast<int>(engine::CookQuality::high) == static_cast<int>(CookQuality::High));

using SettingsFor = std::function<std::expected<std::vector<CookSettings>, std::string>(std::string_view name)>;

// Why `output` needs cooking from `source` with `settings`; empty when it's current.
std::string staleness(const std::filesystem::path& output, const std::filesystem::path& source, const CookSettings& settings) {
    std::error_code error;
    if (!std::filesystem::exists(output, error)) {
        return "missing";
    }
    const auto metadata = assets::ktx2::readMetadata(output);
    if (!metadata) {
        return metadata.error();
    }
    for (const auto& [key, wanted] : cookMetadata(settings)) {
        const auto had = assets::ktx2::findValue(*metadata, key);
        if (!had) {
            return "it doesn't record " + key;
        }
        if (*had != wanted) {
            const std::string what = key.substr(key.rfind('.') + 1); // settings, encoder, version
            return (what == "settings" ? "cooked as " : "cooked with " + what + " ") + std::string(*had) + ", now " + wanted;
        }
    }
    const assets::cooked::SourceCheck check = assets::cooked::checkSource(*metadata, source);
    return check.freshness == assets::cooked::Freshness::Stale ? check.reason : std::string();
}

CookPlan plan(const assets::AssetNames& names, const SettingsFor& settings_for, bool check, std::stop_token stop) {
    const std::filesystem::path& root = names.layout().source_root;
    CookPlan result;
    std::map<std::filesystem::path, std::filesystem::path> claimed; // output -> the name that cooks to it
    for (const std::filesystem::path& relative : listSourceImages(root.empty() ? std::filesystem::path(".") : root, 1000000, stop)) {
        const std::string name = relative.generic_string();
        const auto all = settings_for(name);
        if (!all) {
            result.failed.emplace_back(relative, all.error());
            continue;
        }
        for (const CookSettings& settings : *all) {
            const auto output = cookedPath(names, relative, settings);
            if (!output) {
                result.failed.emplace_back(relative, "has no cooked name (assets.cooked.name)");
                continue;
            }
            const auto [it, fresh] = claimed.emplace(*output, relative);
            if (!fresh) {
                // Sorted order: the later source fails, rather than overwriting the earlier one's file.
                result.failed.emplace_back(relative, "cooks to " + output->string() + ", as " + it->second.string() + " does (assets.cooked.name gives them one name)");
                continue;
            }
            PlannedFile file{.name = relative, .source = names.source(relative), .output = *output, .settings = settings};
            file.reason = check ? staleness(file.output, file.source, settings) : "cooking everything";
            result.files.push_back(std::move(file));
        }
    }
    return result;
}

} // namespace

bool matchName(std::string_view pattern, std::string_view name) {
    while (!pattern.empty()) {
        if (pattern.starts_with("**")) {
            const std::string_view rest = pattern.substr(2);
            if (rest.starts_with('/') && matchName(rest.substr(1), name)) {
                return true; // "**/" as no directory at all
            }
            for (std::size_t i = 0; i <= name.size(); ++i) {
                if (matchName(rest, name.substr(i))) {
                    return true;
                }
            }
            return false;
        }
        if (pattern.front() == '*') {
            const std::string_view rest = pattern.substr(1);
            for (std::size_t i = 0;; ++i) {
                if (matchName(rest, name.substr(i))) {
                    return true;
                }
                if (i == name.size() || name[i] == '/') {
                    return false;
                }
            }
        }
        if (name.empty() || (pattern.front() == '?' ? name.front() == '/' : pattern.front() != name.front())) {
            return false;
        }
        pattern.remove_prefix(1);
        name.remove_prefix(1);
    }
    return name.empty();
}

std::expected<std::vector<CookSettings>, std::string> textureSettings(const engine::TextureCooking& textures, std::string_view name) {
    engine::TextureFormat format = textures.defaults.format;
    engine::CookQuality quality = textures.defaults.quality;
    engine::CookColor color = textures.defaults.color;
    for (const engine::TextureRule& rule : textures.rules) {
        if (matchName(rule.match, name)) {
            format = rule.format.value_or(format);
            quality = rule.quality.value_or(quality);
            color = rule.color.value_or(color);
        }
    }
    std::vector<CookSettings> settings;
    for (const engine::CookColor space : {engine::CookColor::srgb, engine::CookColor::linear}) {
        if (color != space && color != engine::CookColor::both) {
            continue;
        }
        CookSettings one{
            .format = static_cast<TextureFormat>(format),
            .quality = static_cast<CookQuality>(quality),
            .color_space = space == engine::CookColor::srgb ? assets::loaders::ColorSpace::Srgb : assets::loaders::ColorSpace::Linear,
        };
        if (const auto cooked = cookedFormat(one); !cooked) {
            return std::unexpected("cook.textures gives it format " + std::string(config::name(format)) + " with color " + std::string(config::name(space)) + ": " + cooked.error());
        }
        settings.push_back(one);
    }
    return settings;
}

std::size_t CookPlan::stale() const {
    return static_cast<std::size_t>(std::ranges::count_if(files, [](const PlannedFile& file) { return !file.current(); }));
}

CookPlan planCook(const assets::AssetNames& names, const engine::Cook& cook, std::stop_token stop) {
    return plan(names, [&](std::string_view name) { return textureSettings(cook.textures, name); }, true, stop);
}

CookPlan planAll(const assets::AssetNames& names, const CookSettings& settings) {
    return plan(names, [&](std::string_view) { return std::expected<std::vector<CookSettings>, std::string>(std::vector{settings}); }, false, {});
}

CookSummary cookPlan(const CookPlan& plan, unsigned threads, const CookProgress& progress, std::stop_token stop) {
    std::vector<const PlannedFile*> work;
    for (const PlannedFile& file : plan.files) {
        if (!file.current()) {
            work.push_back(&file);
        }
    }
    CookSummary summary;
    if (threads == 0) {
        threads = std::max(1u, std::thread::hardware_concurrency());
    }
    threads = std::min<unsigned>(threads, std::max<std::size_t>(work.size(), 1));

    std::mutex mutex;
    std::atomic<std::size_t> next{0};
    {
        std::vector<std::jthread> workers;
        for (unsigned i = 0; i < threads; ++i) {
            workers.emplace_back([&] {
                for (std::size_t index = next++; index < work.size() && !stop.stop_requested(); index = next++) {
                    const PlannedFile& file = *work[index];
                    auto result = cookFile(file.source, file.output, file.settings);
                    const std::scoped_lock lock(mutex);
                    if (result) {
                        summary.cooked.push_back(std::move(*result));
                    } else {
                        summary.failed.emplace_back(file.name, result.error());
                    }
                    if (progress) {
                        progress(summary.cooked.size() + summary.failed.size(), work.size());
                    }
                }
            });
        }
    } // joins
    summary.failed.insert(summary.failed.end(), plan.failed.begin(), plan.failed.end());
    std::ranges::sort(summary.cooked, {}, &CookedFile::output);
    std::ranges::sort(summary.failed);
    return summary;
}

CookSummary cookDirectory(const assets::AssetNames& names, const CookSettings& settings, unsigned threads, const CookProgress& progress, std::stop_token stop) {
    return cookPlan(planAll(names, settings), threads, progress, stop);
}

} // namespace cook
