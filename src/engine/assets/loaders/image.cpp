#include <engine/assets/loaders/image.hpp>
#include <engine/assets/cooked.hpp>
#include <engine/assets/ktx2.hpp>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <atomic>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <set>
#include <vector>

namespace assets::loaders {

using graphics::primitives::scene::PixelData;
using graphics::primitives::scene::Texture;

namespace {

constexpr usize kLinearSteps = 4096;

const std::array<f32, 256>& srgbToLinear() {
    static const std::array<f32, 256> table = [] {
        std::array<f32, 256> t{};
        for (usize i = 0; i < t.size(); i++) {
            const f32 c = static_cast<f32>(i) / 255.0f;
            t[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return table;
}

const std::array<u8, kLinearSteps + 1>& linearToSrgb() {
    static const std::array<u8, kLinearSteps + 1> table = [] {
        std::array<u8, kLinearSteps + 1> t{};
        for (usize i = 0; i < t.size(); i++) {
            const f32 l = static_cast<f32>(i) / static_cast<f32>(kLinearSteps);
            const f32 c = l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
            t[i] = static_cast<u8>(std::lround(c * 255.0f));
        }
        return t;
    }();
    return table;
}

} // namespace

void buildMipChain(PixelData& pixels) {
    const bool srgb = pixels.format == SG_PIXELFORMAT_SRGB8A8;
    const std::array<f32, 256>& to_linear = srgbToLinear();
    const std::array<u8, kLinearSteps + 1>& to_srgb = linearToSrgb();

    const u32 count = std::min<u32>(static_cast<u32>(std::bit_width(std::max(pixels.width, pixels.height))), SG_MAX_MIPMAPS);
    pixels.levels.clear();
    usize total = 0;
    for (u32 level = 0; level < count; level++) {
        const usize size = usize{std::max(pixels.width >> level, 1u)} * std::max(pixels.height >> level, 1u) * 4;
        pixels.levels.push_back({total, size});
        total += size;
    }
    pixels.bytes.resize(total);

    for (u32 level = 1; level < count; level++) {
        const u32 src_width = std::max(pixels.width >> (level - 1), 1u);
        const u32 src_height = std::max(pixels.height >> (level - 1), 1u);
        const u32 width = std::max(pixels.width >> level, 1u);
        const u32 height = std::max(pixels.height >> level, 1u);
        const u8* src = pixels.bytes.data() + pixels.levels[level - 1].offset;
        u8* dst = pixels.bytes.data() + pixels.levels[level].offset;

        for (u32 y = 0; y < height; y++) {
            const usize y0 = std::min(y * 2, src_height - 1);
            const usize y1 = std::min(y * 2 + 1, src_height - 1);
            for (u32 x = 0; x < width; x++) {
                const usize x0 = std::min(x * 2, src_width - 1);
                const usize x1 = std::min(x * 2 + 1, src_width - 1);
                const std::array<const u8*, 4> texels = {
                    src + (y0 * src_width + x0) * 4,
                    src + (y0 * src_width + x1) * 4,
                    src + (y1 * src_width + x0) * 4,
                    src + (y1 * src_width + x1) * 4,
                };
                for (int c = 0; c < 4; c++) {
                    if (srgb && c < 3) {
                        const f32 sum = to_linear[texels[0][c]] + to_linear[texels[1][c]] + to_linear[texels[2][c]] + to_linear[texels[3][c]];
                        *dst++ = to_srgb[static_cast<usize>(sum * 0.25f * static_cast<f32>(kLinearSteps) + 0.5f)];
                    } else {
                        *dst++ = static_cast<u8>((texels[0][c] + texels[1][c] + texels[2][c] + texels[3][c] + 2) / 4);
                    }
                }
            }
        }
    }
}

Result<PixelData> decodeImage(std::span<const u8> encoded, ColorSpace space) {
    if (encoded.empty() || encoded.size() > static_cast<usize>(std::numeric_limits<int>::max())) {
        return std::unexpected("image data is empty or over 2 GB");
    }
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* decoded = stbi_load_from_memory(encoded.data(), static_cast<int>(encoded.size()), &width, &height, &channels, STBI_rgb_alpha);
    if (decoded == nullptr) {
        return std::unexpected(std::string("image: ") + stbi_failure_reason());
    }
    PixelData pixels;
    pixels.format = space == ColorSpace::Srgb ? SG_PIXELFORMAT_SRGB8A8 : SG_PIXELFORMAT_RGBA8;
    pixels.width = static_cast<u32>(width);
    pixels.height = static_cast<u32>(height);
    const usize size = usize{pixels.width} * pixels.height * 4;
    pixels.bytes.reserve(size + size / 2); // room for the mips
    pixels.bytes.assign(decoded, decoded + size);
    stbi_image_free(decoded);
    buildMipChain(pixels);
    return pixels;
}

namespace {

struct Counters {
        std::atomic<u64> cooked{0}, missing{0}, stale{0}, unusable{0};
};
Counters g_counters;

// Logs `message` about `file` once per process (a stale file would otherwise warn on every load).
void warnOnce(const std::filesystem::path& file, const std::string& message) {
    static std::mutex mutex;
    static std::set<std::filesystem::path> warned;
    const std::scoped_lock lock(mutex);
    if (warned.insert(file).second) {
        RLOG(LL_WARN, "assets: %s", message.c_str());
    }
}

// The cooked file standing in for context.file() in `space`, as pixels; nullopt to load the
// source instead (the reason counted, and logged where it matters).
std::optional<PixelData> lookUpCooked(DecodeContext& context, const CookedLookup& lookup, ColorSpace space) {
    const std::filesystem::path& source = context.file();
    const auto path = lookup.names.cooked(source, space == ColorSpace::Srgb ? "srgb" : "linear");
    if (!path) { // outside the source root: nothing is cooked for it
        g_counters.missing++;
        return std::nullopt;
    }
    context.watch(*path); // a recook, or a first cook, reloads the texture
    std::error_code error;
    if (!std::filesystem::is_regular_file(*path, error)) {
        g_counters.missing++;
        RLOG(LL_DEBUG, "assets: %s: not cooked (%s), the source", source.string().c_str(), path->string().c_str());
        return std::nullopt;
    }
    std::ifstream in(*path, std::ios::binary);
    std::vector<u8> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto view = ktx2::parse(bytes);
    if (!view) {
        g_counters.unusable++;
        warnOnce(*path, path->string() + " can't be used, loading " + source.string() + ": " + view.error());
        return std::nullopt;
    }
    if (view->format.srgb != (space == ColorSpace::Srgb)) {
        g_counters.unusable++;
        warnOnce(*path, path->string() + " is " + std::string(view->format.name) + ", the wrong colour space: loading " + source.string());
        return std::nullopt;
    }
    const auto index = static_cast<usize>(std::ranges::find(ktx2::kFormats, view->format.vk_format, &ktx2::FormatInfo::vk_format) - ktx2::kFormats.begin());
    if (!lookup.sampleable[index]) {
        g_counters.unusable++;
        warnOnce(*path, path->string() + ": this GPU can't sample " + std::string(view->format.name) + ", loading " + source.string());
        return std::nullopt;
    }
    context.watch(source); // stale or not, an edit to the source means another look
    const cooked::SourceCheck check = cooked::checkSource(*view, source);
    if (check.freshness == cooked::Freshness::Stale) {
        g_counters.stale++;
        warnOnce(*path, path->string() + " is stale (" + check.reason + "): loading " + source.string() + " until it is cooked again");
        return std::nullopt;
    }
    g_counters.cooked++;
    RLOG(LL_DEBUG, "assets: %s: cooked, %s", source.string().c_str(), path->string().c_str());
    return decodeKtx2(std::move(bytes)).value_or(PixelData{}); // parsed above: can't fail
}

} // namespace

CookedLookup CookedLookup::query(const AssetNames& names) {
    CookedLookup lookup{.names = names};
    for (usize i = 0; i < ktx2::kFormats.size(); ++i) {
        lookup.sampleable[i] = sg_isvalid() && sg_query_pixelformat(ktx2::kFormats[i].format).sample;
    }
    return lookup;
}

CookedStats cookedStats() {
    return {g_counters.cooked.load(), g_counters.missing.load(), g_counters.stale.load(), g_counters.unusable.load()};
}

void resetCookedStats() {
    g_counters.cooked = 0;
    g_counters.missing = 0;
    g_counters.stale = 0;
    g_counters.unusable = 0;
}

Result<PixelData> decodeImageFile(DecodeContext& context, const CookedLookup* cooked) {
    ColorSpace space = ColorSpace::Srgb;
    if (context.label() == "linear") {
        space = ColorSpace::Linear;
    } else if (!context.label().empty() && context.label() != "srgb") {
        return std::unexpected("unknown image label \"" + context.label() + "\" (srgb, linear)");
    }
    if (const PackedFiles* packed = context.packed()) {
        // A packaged game: the image's cooked file, from the packs, or nothing.
        return packed->readCooked(context.file(), space == ColorSpace::Srgb ? "srgb" : "linear").and_then([](std::vector<u8>&& bytes) { return decodeKtx2(std::move(bytes)); }).transform(prepared);
    }
    if (cooked != nullptr) {
        if (auto pixels = lookUpCooked(context, *cooked, space)) {
            return prepared(std::move(*pixels));
        }
    }
    return context.readFile(context.file()).and_then([space](const std::vector<u8>& bytes) { return decodeImage(bytes, space); }).transform(prepared);
}

Result<PixelData> decodeKtx2(std::vector<u8>&& file) {
    auto view = ktx2::parse(file);
    if (!view) {
        return std::unexpected(view.error());
    }
    PixelData pixels;
    pixels.format = view->format.format;
    pixels.width = view->width;
    pixels.height = view->height;
    for (const ktx2::View::Level& level : view->levels) {
        pixels.levels.push_back({static_cast<usize>(level.offset), static_cast<usize>(level.size)});
    }
    pixels.bytes = std::move(file); // the header comes along: a few hundred bytes
    return pixels;
}

Result<PixelData> decodeKtx2File(DecodeContext& context) {
    if (!context.label().empty() && context.label() != "srgb" && context.label() != "linear") {
        return std::unexpected("unknown image label \"" + context.label() + "\" (srgb, linear)");
    }
    return context.readFile(context.file()).and_then([](std::vector<u8>&& bytes) { return decodeKtx2(std::move(bytes)); }).transform(prepared);
}

PixelData prepared(PixelData pixels) {
    prepareUpload(pixels);
    return pixels;
}

Result<Texture> uploadTexture(UploadContext&, PixelData&& pixels) {
    std::optional<Texture> texture = Texture::tryCreate(std::move(pixels));
    if (!texture) {
        return std::unexpected("the GPU texture could not be created");
    }
    return std::move(*texture);
}

} // namespace assets::loaders
