#include <apps/cooker/cook/cook.hpp>
#include <apps/cooker/cook/encoder.hpp>

#include <engine/assets/ktx2.hpp>
#include <engine/assets/loaders/image.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string_view>
#include <system_error>
#include <thread>

namespace cooker::cook {

namespace {

using graphics::primitives::scene::PixelData;

u64 fnv1a64(std::span<const u8> bytes) {
    u64 hash = 0xcbf29ce484222325ull;
    for (const u8 byte : bytes) {
        hash = (hash ^ byte) * 0x100000001b3ull;
    }
    return hash;
}

std::string hex(u64 value) {
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(value));
    return text;
}

std::expected<std::vector<u8>, std::string> readFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::unexpected("can't open " + path.string());
    }
    std::vector<u8> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (file.bad()) {
        return std::unexpected("can't read " + path.string());
    }
    return bytes;
}

std::string settingsText(const CookSettings& settings) {
    return "format=" + std::string(kTextureFormatNames[static_cast<std::size_t>(settings.format)]) +
           " quality=" + std::string(kCookQualityNames[static_cast<std::size_t>(settings.quality)]) +
           " color=" + std::string(kColorSpaceNames[static_cast<std::size_t>(settings.color_space)]);
}

} // namespace

std::expected<sg_pixel_format, std::string> cookedFormat(const CookSettings& settings) {
    const bool srgb = settings.color_space == assets::loaders::ColorSpace::Srgb;
    switch (settings.format) {
        case TextureFormat::BC7:
            return srgb ? SG_PIXELFORMAT_BC7_SRGBA : SG_PIXELFORMAT_BC7_RGBA;
        case TextureFormat::RGBA8:
            return srgb ? SG_PIXELFORMAT_SRGB8A8 : SG_PIXELFORMAT_RGBA8;
        case TextureFormat::BC5:
        case TextureFormat::BC4:
            if (srgb) {
                return std::unexpected(std::string(kTextureFormatNames[static_cast<std::size_t>(settings.format)]) + " holds data, not colour: cook it with the linear colour space");
            }
            return settings.format == TextureFormat::BC5 ? SG_PIXELFORMAT_BC5_RG : SG_PIXELFORMAT_BC4_R;
    }
    return std::unexpected("unknown texture format");
}

std::expected<Ktx2Texture, std::string> cookPixels(const PixelData& pixels, const CookSettings& settings) {
    const auto format = cookedFormat(settings);
    if (!format) {
        return std::unexpected(format.error());
    }
    if (pixels.format != SG_PIXELFORMAT_RGBA8 && pixels.format != SG_PIXELFORMAT_SRGB8A8) {
        return std::unexpected("cook: source pixels must be RGBA8 or SRGB8A8");
    }
    if (pixels.levels.empty()) {
        return std::unexpected("cook: source has no levels");
    }

    Ktx2Texture texture{.format = *format, .width = pixels.width, .height = pixels.height};
    const Encoder& coder = encoder(settings.encoder);
    for (u32 level = 0; level < pixels.levels.size(); ++level) {
        const PixelData::Level& source = pixels.levels[level];
        const RgbaLevel rgba{
            .width = assets::ktx2::levelExtent(pixels.width, level),
            .height = assets::ktx2::levelExtent(pixels.height, level),
            .pixels = std::span(pixels.bytes).subspan(source.offset, source.size),
        };
        if (rgba.pixels.size() != usize{rgba.width} * rgba.height * 4) {
            return std::unexpected("cook: level " + std::to_string(level) + " of the source has the wrong size");
        }
        if (settings.format == TextureFormat::RGBA8) {
            texture.levels.emplace_back(rgba.pixels.begin(), rgba.pixels.end());
            continue;
        }
        if (!coder.supports(settings.format)) {
            return std::unexpected(std::string(coder.name) + " can't encode " + std::string(kTextureFormatNames[static_cast<std::size_t>(settings.format)]));
        }
        auto encoded = coder.encode(rgba, settings.format, settings);
        if (!encoded) {
            return std::unexpected(encoded.error());
        }
        texture.levels.push_back(std::move(*encoded));
    }
    texture.metadata = {
        {"gameengine.cook.settings", settingsText(settings)},
        {"gameengine.cook.encoder", std::string(coder.name) + " " + std::to_string(coder.version)},
        {"gameengine.cook.version", std::to_string(kCookVersion)},
    };
    return texture;
}

std::expected<CookedTexture, std::string> cookSource(const std::filesystem::path& source, const CookSettings& settings) {
    std::error_code error;
    const auto modified = std::filesystem::last_write_time(source, error);
    if (error) {
        return std::unexpected("can't stat " + source.string() + ": " + error.message());
    }
    const auto bytes = readFile(source);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    auto pixels = assets::loaders::decodeImage(*bytes, settings.color_space);
    if (!pixels) {
        return std::unexpected(pixels.error());
    }
    auto texture = cookPixels(*pixels, settings);
    if (!texture) {
        return std::unexpected(texture.error());
    }
    texture->metadata.insert(texture->metadata.end(), {
                                                          {"gameengine.source", source.generic_string()},
                                                          {"gameengine.source.size", std::to_string(bytes->size())},
                                                          {"gameengine.source.mtime", std::to_string(modified.time_since_epoch().count())},
                                                          {"gameengine.source.fnv1a64", hex(fnv1a64(*bytes))},
                                                      });
    return CookedTexture{std::move(*pixels), std::move(*texture), bytes->size()};
}

std::expected<CookedFile, std::string> cookFile(const std::filesystem::path& source, const std::filesystem::path& output, const CookSettings& settings) {
    const auto cooked = cookSource(source, settings);
    if (!cooked) {
        return std::unexpected(cooked.error());
    }
    if (auto written = writeKtx2(cooked->cooked, output); !written) {
        return std::unexpected(written.error());
    }
    std::error_code error;
    return CookedFile{source, output, cooked->source_bytes, std::filesystem::file_size(output, error)};
}

std::optional<std::filesystem::path> cookedPath(const assets::AssetNames& names, const std::filesystem::path& source, const CookSettings& settings) {
    return names.cooked(source, kColorSpaceNames[static_cast<std::size_t>(settings.color_space)]);
}

bool isSourceImage(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return std::tolower(c); });
    constexpr std::array<std::string_view, 5> kExtensions = {".png", ".jpg", ".jpeg", ".tga", ".bmp"};
    return std::ranges::find(kExtensions, extension) != kExtensions.end();
}

std::vector<std::filesystem::path> listSourceImages(const std::filesystem::path& root, std::size_t limit, std::stop_token stop) {
    std::vector<std::filesystem::path> files;
    std::error_code error;
    const auto options = std::filesystem::directory_options::skip_permission_denied;
    for (auto it = std::filesystem::recursive_directory_iterator(root, options, error);
         !error && it != std::filesystem::recursive_directory_iterator() && !stop.stop_requested(); it.increment(error)) {
        if (it->is_directory(error) && it->path().filename().string().starts_with(".")) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(error) && isSourceImage(it->path())) {
            if (files.size() == limit) {
                break;
            }
            files.push_back(it->path().lexically_relative(root));
        }
    }
    std::ranges::sort(files);
    return files;
}

CookSummary cookDirectory(const assets::AssetNames& names, const CookSettings& settings, unsigned threads, const CookProgress& progress, std::stop_token stop) {
    const std::filesystem::path& root = names.layout().source_root;
    std::vector<std::filesystem::path> sources = listSourceImages(root.empty() ? std::filesystem::path(".") : root);

    // Each source's cooked file, decided up front: a pattern that gives two sources one name
    // fails the later ones (in sorted order), rather than letting them overwrite each other.
    CookSummary summary;
    std::vector<std::filesystem::path> outputs;
    std::map<std::filesystem::path, std::filesystem::path> claimed; // output -> its source
    std::erase_if(sources, [&](const std::filesystem::path& relative) {
        const auto output = cookedPath(names, relative, settings);
        if (!output) {
            summary.failed.emplace_back(relative, "has no cooked name (assets.cooked.name)");
            return true;
        }
        const auto [it, fresh] = claimed.emplace(*output, relative);
        if (!fresh) {
            summary.failed.emplace_back(relative, "cooks to " + output->string() + ", as " + it->second.string() + " does (assets.cooked.name gives them one name)");
            return true;
        }
        outputs.push_back(*output);
        return false;
    });
    const std::size_t total = sources.size() + summary.failed.size();

    if (threads == 0) {
        threads = std::max(1u, std::thread::hardware_concurrency());
    }
    threads = std::min<unsigned>(threads, std::max<std::size_t>(sources.size(), 1));

    std::mutex mutex;
    std::atomic<std::size_t> next{0};
    {
        std::vector<std::jthread> workers;
        for (unsigned i = 0; i < threads; ++i) {
            workers.emplace_back([&] {
                for (std::size_t index = next++; index < sources.size() && !stop.stop_requested(); index = next++) {
                    const std::filesystem::path& relative = sources[index];
                    auto result = cookFile(names.source(relative), outputs[index], settings);
                    const std::scoped_lock lock(mutex);
                    if (result) {
                        summary.cooked.push_back(std::move(*result));
                    } else {
                        summary.failed.emplace_back(relative, result.error());
                    }
                    if (progress) {
                        progress(summary.cooked.size() + summary.failed.size(), total);
                    }
                }
            });
        }
    } // joins
    std::ranges::sort(summary.cooked, {}, &CookedFile::source);
    std::ranges::sort(summary.failed);
    return summary;
}

} // namespace cooker::cook
