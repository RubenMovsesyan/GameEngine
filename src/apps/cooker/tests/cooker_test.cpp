#define RLOG_IMPLEMENTATION
#include <rlog.h>

// Headless checks of libs/cook (no window, no GPU): each encoder's output decoded back and
// measured, the KTX2 files' layout byte by byte and read back by the engine's parser, and
// cooking files and directories.
//
//   ./run cooker_test                          exits non-zero if anything fails (./check runs it,
//                                              also under ASan and TSan)
//   ./run cooker_test --fixtures <dir>         also: the engine's checked-in .ktx2 fixtures
//                                              (templates/sandboxes/asset_test/fixtures) are what
//                                              the cooker writes today, byte for byte
//   ./run cooker_test --update-fixtures <dir>  write them

#include <libs/cook/cook.hpp>
#include <libs/cook/decode.hpp>
#include <libs/cook/encoder.hpp>
#include <libs/cook/pack_writer.hpp>
#include <libs/cook/plan.hpp>

#include <engine/assets/cooked.hpp>
#include <engine/assets/asset_library.hpp>
#include <engine/assets/ktx2.hpp>
#include <engine/assets/loaders/gltf.hpp>
#include <engine/assets/pack.hpp>
#include <engine/assets/loaders/image.hpp>
#include <libs/testing/generated_assets.hpp>

#include <unistd.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

namespace {

namespace ktx2 = assets::ktx2;
using assets::loaders::ColorSpace;
using cook::CookSettings;
using cook::TextureFormat;
using graphics::primitives::scene::PixelData;

int g_checks = 0;
int g_failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(condition)) {                                                  \
            g_failures++;                                                    \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        }                                                                    \
    } while (0)

// A test image with what real textures have: smooth gradients, edges, and fine noise. sRGB- or
// linear-tagged RGBA8 with its full mip chain, as the engine's decoder returns it.
PixelData testImage(u32 width, u32 height, ColorSpace space, u32 seed = 1) {
    PixelData pixels;
    pixels.format = space == ColorSpace::Srgb ? SG_PIXELFORMAT_SRGB8A8 : SG_PIXELFORMAT_RGBA8;
    pixels.width = width;
    pixels.height = height;
    pixels.bytes.resize(usize{width} * height * 4);
    u32 state = seed * 2654435761u;
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            state = state * 1664525u + 1013904223u;
            const f32 noise = static_cast<f32>(state >> 24) / 255.0f - 0.5f;
            const f32 u = static_cast<f32>(x) / static_cast<f32>(width);
            const f32 v = static_cast<f32>(y) / static_cast<f32>(height);
            const bool stripe = ((x / 24) + (y / 24)) % 2 == 0;
            u8* texel = &pixels.bytes[(usize{y} * width + x) * 4];
            texel[0] = static_cast<u8>(std::clamp(255.0f * u + 12.0f * noise, 0.0f, 255.0f));
            texel[1] = static_cast<u8>(std::clamp(255.0f * (0.5f + 0.5f * std::sin(6.0f * v)) + 12.0f * noise, 0.0f, 255.0f));
            texel[2] = static_cast<u8>(stripe ? 200 : 40);
            texel[3] = static_cast<u8>(std::clamp(255.0f * (1.0f - 0.5f * u * v), 0.0f, 255.0f));
        }
    }
    pixels.levels = {{0, pixels.bytes.size()}};
    assets::loaders::buildMipChain(pixels);
    return pixels;
}

cook::RgbaLevel level(const PixelData& pixels, u32 index) {
    return {ktx2::levelExtent(pixels.width, index), ktx2::levelExtent(pixels.height, index), std::span(pixels.bytes).subspan(pixels.levels[index].offset, pixels.levels[index].size)};
}

// Encodes level `index` and returns its PSNR against the source.
double roundTrip(const PixelData& pixels, u32 index, cook::TextureFormat format, const cook::CookSettings& settings, u32 channels) {
    const cook::RgbaLevel source = level(pixels, index);
    const auto encoded = cook::encoder(settings.encoder).encode(source, format, settings);
    CHECK(encoded.has_value());
    if (!encoded) {
        return 0.0;
    }
    const ktx2::FormatInfo info = *ktx2::formatInfo(format == cook::TextureFormat::BC4 ? SG_PIXELFORMAT_BC4_R : format == cook::TextureFormat::BC5 ? SG_PIXELFORMAT_BC5_RG
                                                                                                                                       : SG_PIXELFORMAT_BC7_RGBA);
    CHECK(encoded->size() == ktx2::levelByteSize(info, source.width, source.height));
    const auto decoded = cook::decodeLevel(info.format, *encoded, source.width, source.height);
    CHECK(decoded.has_value());
    return decoded ? cook::psnr(source.pixels, *decoded, channels) : 0.0;
}

// Floors a few dB under what the encoders measure on testImage() (BC7 ~48 dB, BC4/BC5 ~51-53).
// Tight on purpose: a broken block fetch (every row of a block read from the first) still scores
// ~37 dB, which a loose "looks fine" floor of 35 would pass.
constexpr double kBc7MinDb = 45.0;
// The same pattern squeezed into 70x45 is harder (~40 dB; 72x48, with no partial edge blocks,
// measures the same, so it's the content, not the edges).
constexpr double kBc7SmallMinDb = 38.0;
constexpr double kBc45MinDb = 48.0;

void testBc7() {
    for (const ColorSpace space : {ColorSpace::Srgb, ColorSpace::Linear}) {
        const PixelData pixels = testImage(256, 256, space);
        double previous = 0.0;
        for (const cook::CookQuality quality : {cook::CookQuality::Fast, cook::CookQuality::Normal, cook::CookQuality::High}) {
            const cook::CookSettings settings{.format = cook::TextureFormat::BC7, .quality = quality, .color_space = space};
            const double db = roundTrip(pixels, 0, cook::TextureFormat::BC7, settings, 4);
            std::printf("  BC7 %s %s: %.1f dB\n", cook::kColorSpaceNames[static_cast<usize>(space)].data(), cook::kCookQualityNames[static_cast<usize>(quality)].data(), db);
            CHECK(db > kBc7MinDb);
            CHECK(db > previous - 0.5); // more effort never makes it noticeably worse
            previous = db;
        }
        // Sizes that aren't a multiple of 4 (edge blocks), and the 1x1 tail of the chain.
        const PixelData odd = testImage(70, 45, space, 7);
        const cook::CookSettings settings{.format = cook::TextureFormat::BC7, .color_space = space};
        const double edges = roundTrip(odd, 0, cook::TextureFormat::BC7, settings, 4);
        const double tail = roundTrip(odd, static_cast<u32>(odd.levels.size() - 1), cook::TextureFormat::BC7, settings, 4);
        std::printf("  BC7 %s 70x45: %.1f dB, its 1x1 level: %.1f dB\n", cook::kColorSpaceNames[static_cast<usize>(space)].data(), edges, tail);
        CHECK(edges > kBc7SmallMinDb);
        CHECK(tail > kBc7MinDb);
    }
}

void testBc4Bc5() {
    const PixelData pixels = testImage(128, 128, ColorSpace::Linear);
    for (const cook::CookQuality quality : {cook::CookQuality::Fast, cook::CookQuality::High}) {
        const cook::CookSettings settings{.quality = quality, .color_space = ColorSpace::Linear};
        const double bc5 = roundTrip(pixels, 0, cook::TextureFormat::BC5, settings, 2);
        const double bc4 = roundTrip(pixels, 0, cook::TextureFormat::BC4, settings, 1);
        std::printf("  BC5 %s: %.1f dB, BC4: %.1f dB\n", cook::kCookQualityNames[static_cast<usize>(quality)].data(), bc5, bc4);
        CHECK(bc5 > kBc45MinDb);
        CHECK(bc4 > kBc45MinDb);
    }
}

void testEncoderErrors() {
    const cook::Encoder& coder = cook::encoder(cook::EncoderId::Bc7encRdo);
    CHECK(coder.name == "bc7enc_rdo");
    CHECK(!coder.supports(cook::TextureFormat::RGBA8));
    const std::vector<u8> pixels(16 * 4);
    CHECK(!coder.encode({4, 4, pixels}, cook::TextureFormat::RGBA8, {}).has_value());
    CHECK(!coder.encode({4, 5, pixels}, cook::TextureFormat::BC7, {}).has_value()); // size mismatch
    CHECK(!coder.encode({0, 0, {}}, cook::TextureFormat::BC7, {}).has_value());

    // Deterministic: the same input gives the same bytes.
    const PixelData image = testImage(64, 64, ColorSpace::Srgb);
    CHECK(coder.encode(level(image, 0), cook::TextureFormat::BC7, {}) == coder.encode(level(image, 0), cook::TextureFormat::BC7, {}));
    // ... and the quality setting reaches the library: more effort gives different blocks.
    CHECK(coder.encode(level(image, 0), cook::TextureFormat::BC7, {.quality = cook::CookQuality::Fast}) != coder.encode(level(image, 0), cook::TextureFormat::BC7, {.quality = cook::CookQuality::High}));
}

void testCookedFormat() {
    const auto format = [](cook::TextureFormat f, ColorSpace s) { return cook::cookedFormat({.format = f, .color_space = s}); };
    CHECK(format(cook::TextureFormat::BC7, ColorSpace::Srgb) == SG_PIXELFORMAT_BC7_SRGBA);
    CHECK(format(cook::TextureFormat::BC7, ColorSpace::Linear) == SG_PIXELFORMAT_BC7_RGBA);
    CHECK(format(cook::TextureFormat::RGBA8, ColorSpace::Srgb) == SG_PIXELFORMAT_SRGB8A8);
    CHECK(format(cook::TextureFormat::BC5, ColorSpace::Linear) == SG_PIXELFORMAT_BC5_RG);
    CHECK(format(cook::TextureFormat::BC4, ColorSpace::Linear) == SG_PIXELFORMAT_BC4_R);
    CHECK(!format(cook::TextureFormat::BC5, ColorSpace::Srgb).has_value()); // data is never sRGB
    CHECK(!format(cook::TextureFormat::BC4, ColorSpace::Srgb).has_value());
}

// --- KTX2 layout, read back independently of the writer ---------------------------------------

u32 read32(std::span<const u8> bytes, u64 offset) {
    u32 value = 0;
    std::memcpy(&value, &bytes[offset], 4);
    return value;
}
u64 read64(std::span<const u8> bytes, u64 offset) {
    u64 value = 0;
    std::memcpy(&value, &bytes[offset], 8);
    return value;
}

// Every rule of the KTX2 spec the writer has to follow, checked on `file`, which should hold
// `texture`. Returns the key/value pairs.
std::vector<std::pair<std::string, std::string>> checkLayout(std::span<const u8> file, const cook::Ktx2Texture& texture) {
    std::vector<std::pair<std::string, std::string>> metadata;
    CHECK(file.size() >= 80);
    if (file.size() < 80) {
        return metadata;
    }
    const ktx2::FormatInfo info = *ktx2::formatInfo(texture.format);
    const u32 levels = static_cast<u32>(texture.levels.size());

    CHECK(std::memcmp(file.data(), ktx2::kIdentifier.data(), 12) == 0);
    CHECK(read32(file, 12) == info.vk_format);
    CHECK(read32(file, 16) == 1); // typeSize
    CHECK(read32(file, 20) == texture.width);
    CHECK(read32(file, 24) == texture.height);
    CHECK(read32(file, 28) == 0); // depth
    CHECK(read32(file, 32) == 0); // layers
    CHECK(read32(file, 36) == 1); // faces
    CHECK(read32(file, 40) == levels);
    CHECK(read32(file, 44) == 0); // no supercompression
    const u32 dfd_offset = read32(file, 48);
    const u32 dfd_length = read32(file, 52);
    const u32 kvd_offset = read32(file, 56);
    const u32 kvd_length = read32(file, 60);
    CHECK(read64(file, 64) == 0 && read64(file, 72) == 0); // no supercompression global data

    // DFD: right after the level index; its first word is its own length.
    CHECK(dfd_offset == 80 + 24 * levels);
    CHECK(dfd_offset % 4 == 0);
    CHECK(read32(file, dfd_offset) == dfd_length);
    const u16 block_size = static_cast<u16>(read32(file, dfd_offset + 8) >> 16);
    CHECK(dfd_length == 4u + block_size);
    CHECK((block_size - 24) % 16 == 0);
    CHECK(file[dfd_offset + 12] == static_cast<u8>(info.model));
    CHECK(file[dfd_offset + 14] == (info.srgb ? 2 : 1)); // transfer function
    CHECK(file[dfd_offset + 16] == info.block_width - 1);
    CHECK(file[dfd_offset + 17] == info.block_height - 1);
    CHECK(file[dfd_offset + 20] == info.block_bytes);

    // KVD: 4-aligned after the DFD, keys sorted, each entry padded to 4.
    CHECK(kvd_offset == dfd_offset + dfd_length);
    u64 cursor = kvd_offset;
    while (cursor < u64{kvd_offset} + kvd_length) {
        const u32 length = read32(file, cursor);
        const char* text = reinterpret_cast<const char*>(&file[cursor + 4]);
        const std::string key(text);
        const std::string value(text + key.size() + 1);
        CHECK(key.size() + 1 + value.size() + 1 == length);
        CHECK(metadata.empty() || metadata.back().first < key);
        metadata.emplace_back(key, value);
        cursor += 4 + length;
        cursor = (cursor + 3) / 4 * 4;
    }
    CHECK(cursor == u64{kvd_offset} + kvd_length);

    // Levels: stored smallest first, aligned, back to back (but for padding) to the end of the file.
    u64 end = cursor;
    for (u32 index = levels; index-- > 0;) {
        const u64 offset = read64(file, 80 + 24 * index);
        const u64 length = read64(file, 80 + 24 * index + 8);
        CHECK(read64(file, 80 + 24 * index + 16) == length); // uncompressed length
        CHECK(offset >= end);
        CHECK(offset - end < ktx2::levelAlignment(info));
        CHECK(offset % ktx2::levelAlignment(info) == 0);
        CHECK(length == ktx2::levelByteSize(info, ktx2::levelExtent(texture.width, index), ktx2::levelExtent(texture.height, index)));
        CHECK(offset + length <= file.size());
        if (offset + length <= file.size()) {
            CHECK(std::memcmp(&file[offset], texture.levels[index].data(), length) == 0);
        }
        end = offset + length;
    }
    CHECK(end == file.size());
    return metadata;
}

std::string find(const std::vector<std::pair<std::string, std::string>>& metadata, const std::string& key) {
    for (const auto& [k, v] : metadata) {
        if (k == key) {
            return v;
        }
    }
    return "<missing>";
}

void testKtx2Layout() {
    struct Case {
            cook::TextureFormat format;
            ColorSpace space;
            u32 width, height;
    };
    for (const Case& test : {Case{cook::TextureFormat::BC7, ColorSpace::Srgb, 256, 256}, Case{cook::TextureFormat::BC7, ColorSpace::Linear, 70, 45}, Case{cook::TextureFormat::BC5, ColorSpace::Linear, 64, 32}, Case{cook::TextureFormat::BC4, ColorSpace::Linear, 33, 9}, Case{cook::TextureFormat::RGBA8, ColorSpace::Srgb, 13, 7}, Case{cook::TextureFormat::RGBA8, ColorSpace::Linear, 1, 1}}) {
        const cook::CookSettings settings{.format = test.format, .color_space = test.space};
        const auto texture = cook::cookPixels(testImage(test.width, test.height, test.space), settings);
        CHECK(texture.has_value());
        if (!texture) {
            continue;
        }
        CHECK(texture->levels.size() == static_cast<usize>(std::bit_width(std::max(test.width, test.height))));
        const auto file = cook::encodeKtx2(*texture);
        CHECK(file.has_value());
        if (!file) {
            continue;
        }
        const auto metadata = checkLayout(*file, *texture);
        CHECK(find(metadata, "KTXwriter") == "GameEngine cooker");
        CHECK(find(metadata, "gameengine.cook.encoder") == "bc7enc_rdo 1");
        CHECK(find(metadata, "gameengine.cook.version") == std::to_string(cook::kCookVersion));
        CHECK(find(metadata, "gameengine.cook.settings").starts_with("format="));

        // A single level (no mips) is a valid file too.
        cook::Ktx2Texture one = *texture;
        one.levels.resize(1);
        const auto single = cook::encodeKtx2(one);
        CHECK(single.has_value());
        if (single) {
            checkLayout(*single, one);
        }
    }
}

void testKtx2Rejects() {
    const auto texture = cook::cookPixels(testImage(16, 16, ColorSpace::Srgb), {});
    CHECK(texture.has_value());
    if (!texture) {
        return;
    }
    cook::Ktx2Texture bad = *texture;
    bad.levels[1].pop_back();
    CHECK(!cook::encodeKtx2(bad).has_value()); // level of the wrong size

    bad = *texture;
    bad.levels.push_back(bad.levels.back());
    CHECK(!cook::encodeKtx2(bad).has_value()); // more levels than a 16x16 chain has

    bad = *texture;
    bad.metadata.emplace_back("KTXorientation", "rd");
    CHECK(!cook::encodeKtx2(bad).has_value()); // reserved key

    bad = *texture;
    bad.metadata.emplace_back("gameengine.cook.version", "2");
    CHECK(!cook::encodeKtx2(bad).has_value()); // duplicate key

    bad = *texture;
    bad.format = SG_PIXELFORMAT_R32F;
    CHECK(!cook::encodeKtx2(bad).has_value()); // not a format we write

    bad = *texture;
    bad.levels.clear();
    CHECK(!cook::encodeKtx2(bad).has_value());
}

// --- Files and directories ----------------------------------------------------------------------

std::vector<u8> readAll(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// Every format the engine loads, in both colour spaces where it has them, at a block-aligned
// size and an odd one: written by the cooker, read by the engine (assets::ktx2::parse and the
// .ktx2 decoder), level by level the same bytes.
void testKtx2Read() {
    struct Case {
            cook::TextureFormat format;
            ColorSpace space;
    };
    const Case cases[] = {
        {cook::TextureFormat::BC7, ColorSpace::Srgb},   {cook::TextureFormat::BC7, ColorSpace::Linear},
        {cook::TextureFormat::RGBA8, ColorSpace::Srgb}, {cook::TextureFormat::RGBA8, ColorSpace::Linear},
        {cook::TextureFormat::BC5, ColorSpace::Linear}, {cook::TextureFormat::BC4, ColorSpace::Linear},
    };
    for (const Case& test : cases) {
        for (const auto& [width, height] : {std::pair<u32, u32>{256, 256}, std::pair<u32, u32>{70, 45}}) {
            const auto texture = cook::cookPixels(testImage(width, height, test.space, 3), {.format = test.format, .quality = cook::CookQuality::Fast, .color_space = test.space});
            CHECK(texture.has_value());
            if (!texture) {
                continue;
            }
            const auto file = cook::encodeKtx2(*texture);
            CHECK(file.has_value());
            if (!file) {
                continue;
            }
            const auto view = ktx2::parse(*file);
            CHECK(view.has_value());
            if (!view) {
                std::printf("  parse: %s\n", view.error().c_str());
                continue;
            }
            CHECK(view->format.format == texture->format);
            CHECK(view->width == width && view->height == height);
            CHECK(view->levels.size() == texture->levels.size());
            for (usize i = 0; i < std::min(view->levels.size(), texture->levels.size()); ++i) {
                const auto& level = view->levels[i];
                CHECK(level.width == ktx2::levelExtent(width, static_cast<u32>(i)) && level.height == ktx2::levelExtent(height, static_cast<u32>(i)));
                CHECK(level.size == texture->levels[i].size());
                CHECK(std::memcmp(file->data() + level.offset, texture->levels[i].data(), texture->levels[i].size()) == 0);
            }
            CHECK(view->metadata.size() == texture->metadata.size() + 1); // + KTXwriter
            for (const auto& [key, value] : texture->metadata) {
                CHECK(view->value(key) == value);
            }
            CHECK(view->value("KTXwriter") == "GameEngine cooker");
            CHECK(!view->value("missing"));

            // The engine's decoder: the file itself becomes the pixels; no level is copied.
            const auto pixels = assets::loaders::decodeKtx2(std::vector<u8>(*file));
            CHECK(pixels.has_value());
            if (pixels) {
                CHECK(pixels->format == texture->format && pixels->width == width && pixels->height == height);
                CHECK(pixels->bytes.size() == file->size());
                CHECK(pixels->levels.size() == texture->levels.size());
                for (usize i = 0; i < std::min(pixels->levels.size(), texture->levels.size()); ++i) {
                    CHECK(pixels->levels[i].size == texture->levels[i].size());
                    CHECK(std::memcmp(pixels->bytes.data() + pixels->levels[i].offset, texture->levels[i].data(), texture->levels[i].size()) == 0);
                }
            }
        }
    }
}

// The engine's .ktx2 fixtures (templates/sandboxes/asset_test/fixtures/): small cooked files the
// engine's tests load, checked in because the engine can't run the cooker. Each is a 70x45
// testImage cooked at fast quality (odd sizes: partial edge blocks, a 7-level chain to 1x1).
// `update`: write them; otherwise they must match what the cooker writes now, byte for byte.
void testFixtures(const std::filesystem::path& dir, bool update) {
    struct Fixture {
            const char* name;
            cook::TextureFormat format;
            ColorSpace space;
    };
    const Fixture fixtures[] = {
        {"bc7_srgb.ktx2", cook::TextureFormat::BC7, ColorSpace::Srgb},
        {"bc5_linear.ktx2", cook::TextureFormat::BC5, ColorSpace::Linear},
        {"rgba8_srgb.ktx2", cook::TextureFormat::RGBA8, ColorSpace::Srgb},
    };
    for (const Fixture& fixture : fixtures) {
        const auto texture = cook::cookPixels(testImage(70, 45, fixture.space, 5), {.format = fixture.format, .quality = cook::CookQuality::Fast, .color_space = fixture.space});
        CHECK(texture.has_value());
        if (!texture) {
            continue;
        }
        const std::filesystem::path path = dir / fixture.name;
        if (update) {
            CHECK(cook::writeKtx2(*texture, path).has_value());
            std::printf("  wrote %s\n", path.string().c_str());
            continue;
        }
        const auto file = cook::encodeKtx2(*texture);
        const bool same = file && readAll(path) == *file;
        CHECK(same);
        if (!same) {
            std::printf("  %s isn't what the cooker writes now: cooker_test --update-fixtures %s\n", path.string().c_str(), dir.string().c_str());
        }
    }
}

// assets::cooked::checkSource on a file the cooker wrote: fresh as written; fresh after a touch
// (same bytes, new time: the hash decides); stale after an edit; trusted with no source.
void testFreshness(const std::filesystem::path& dir) {
    namespace cooked = assets::cooked;
    std::filesystem::create_directories(dir / "fresh");
    const std::filesystem::path source = dir / "fresh" / "f.tga";
    testing::writeTga(source, 32, 9);
    const std::filesystem::path output = dir / "fresh" / "f.ktx2";
    CHECK(cook::cookFile(source, output, {}).has_value());
    const auto check = [&] {
        const std::vector<u8> bytes = readAll(output);
        const auto view = ktx2::parse(bytes);
        return view ? cooked::checkSource(*view, source) : cooked::SourceCheck{cooked::Freshness::Stale, view.error()};
    };
    CHECK(check().freshness == cooked::Freshness::Fresh);
    std::filesystem::last_write_time(source, std::filesystem::last_write_time(source) + std::chrono::seconds(5));
    CHECK(check().freshness == cooked::Freshness::Fresh); // touched: the bytes still match
    {
        std::vector<u8> bytes = readAll(source);
        bytes.back() ^= 0xFF; // same size, other contents
        std::ofstream(source, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    const cooked::SourceCheck edited = check();
    CHECK(edited.freshness == cooked::Freshness::Stale && edited.reason.find("changed") != std::string::npos);
    testing::writeTga(source, 64, 9); // another size
    CHECK(check().reason.find("bytes, it was") != std::string::npos);
    std::filesystem::remove(source);
    CHECK(check().freshness == cooked::Freshness::NoSource);

    // A file that doesn't say what it was cooked from (cookPixels alone) is never fresh.
    testing::writeTga(source, 32, 9);
    const auto bare = cook::encodeKtx2(*cook::cookPixels(testImage(8, 8, ColorSpace::Srgb), {}));
    const auto view = ktx2::parse(*bare);
    CHECK(view && cooked::checkSource(*view, source).freshness == cooked::Freshness::Stale);
    CHECK(cooked::hex64(cooked::fnv1a64(std::vector<u8>{'a'})) == "af63dc4c8601ec8c"); // FNV-1a's published value for "a"
}

void testMatchName() {
    CHECK(cook::matchName("textures/wood.png", "textures/wood.png"));
    CHECK(!cook::matchName("textures/wood.png", "textures/wood.jpg"));
    CHECK(cook::matchName("*.png", "wood.png"));
    CHECK(!cook::matchName("*.png", "textures/wood.png")); // * stops at /
    CHECK(cook::matchName("**/*.png", "textures/wood.png"));
    CHECK(cook::matchName("**/*.png", "wood.png"));           // **/ as no directory
    CHECK(cook::matchName("**/*_nor*", "a/b/c/wood_nor_gl_1k.jpg"));
    CHECK(!cook::matchName("**/*_nor*", "a/b/wood_diff.jpg"));
    CHECK(cook::matchName("ui/**", "ui/icons/x.png"));
    CHECK(!cook::matchName("ui/**", "uix/a.png"));
    CHECK(cook::matchName("**", "anything/at/all.png"));
    CHECK(cook::matchName("t?xtures/*", "textures/a.png"));
    CHECK(!cook::matchName("a?b", "a/b"));                    // ? isn't /
    CHECK(cook::matchName("", ""));
    CHECK(!cook::matchName("", "a"));
}

void testTextureSettings() {
    using cook::TextureFormat;
    engine::TextureCooking textures;
    textures.defaults = {.format = engine::TextureFormat::bc7, .quality = engine::CookQuality::fast, .color = engine::CookColor::srgb};
    textures.rules = {
        {.match = "**/*_nor*", .format = engine::TextureFormat::bc5, .color = engine::CookColor::linear},
        {.match = "ui/**", .format = engine::TextureFormat::rgba8},
        {.match = "ui/hq/**", .quality = engine::CookQuality::high},
        {.match = "**/*_both*", .color = engine::CookColor::both},
    };
    const auto plain = cook::textureSettings(textures, "a/wood.png");
    CHECK(plain && plain->size() == 1 && plain->front().format == TextureFormat::BC7 && plain->front().quality == cook::CookQuality::Fast &&
          plain->front().color_space == ColorSpace::Srgb);
    const auto normal = cook::textureSettings(textures, "a/wood_nor.png");
    CHECK(normal && normal->size() == 1 && normal->front().format == TextureFormat::BC5 && normal->front().color_space == ColorSpace::Linear);
    const auto ui = cook::textureSettings(textures, "ui/hq/logo.png"); // two rules: each sets its own key
    CHECK(ui && ui->front().format == TextureFormat::RGBA8 && ui->front().quality == cook::CookQuality::High);
    const auto both = cook::textureSettings(textures, "x_both.png");
    CHECK(both && both->size() == 2 && (*both)[0].color_space == ColorSpace::Srgb && (*both)[1].color_space == ColorSpace::Linear);
    const auto bad = cook::textureSettings(textures, "x_nor_both.png"); // BC5 in sRGB: refused, by name
    CHECK(!bad && bad.error().find("bc5") != std::string::npos && bad.error().find("srgb") != std::string::npos);
}

// planCook: what's missing, current, and stale for which reason; cookPlan cooks only the stale.
void testPlan(const std::filesystem::path& dir) {
    const std::filesystem::path root = dir / "plan";
    std::filesystem::create_directories(root / "t");
    testing::writeTga(root / "t" / "a.tga", 32, 1);
    testing::writeTga(root / "t" / "b_nor.tga", 16, 2);
    const assets::AssetNames names = *assets::AssetNames::make({.source_root = root, .cooked_root = dir / "plan_cooked"});
    engine::Cook settings;
    settings.textures.defaults.quality = engine::CookQuality::fast;
    settings.textures.rules = {{.match = "**/*_nor*", .format = engine::TextureFormat::bc5, .color = engine::CookColor::linear}};

    const cook::CookPlan first = cook::planCook(names, settings);
    CHECK(first.files.size() == 2 && first.stale() == 2 && first.failed.empty());
    CHECK(first.files.size() == 2 && first.files[0].reason == "missing" && first.files[1].settings.format == cook::TextureFormat::BC5);
    const cook::CookSummary cooked = cook::cookPlan(first, 2);
    CHECK(cooked.cooked.size() == 2 && cooked.failed.empty());
    CHECK(std::filesystem::exists(dir / "plan_cooked" / "t" / "b_nor.tga@linear.ktx2"));

    const cook::CookPlan again = cook::planCook(names, settings);
    CHECK(again.stale() == 0);
    CHECK(cook::cookPlan(again).cooked.empty()); // nothing to do

    std::filesystem::last_write_time(root / "t" / "a.tga", std::filesystem::last_write_time(root / "t" / "a.tga") + std::chrono::seconds(5));
    CHECK(cook::planCook(names, settings).stale() == 0); // touched: the same bytes
    testing::writeTga(root / "t" / "a.tga", 32, 7); // same size, other pixels
    const cook::CookPlan edited = cook::planCook(names, settings);
    CHECK(edited.stale() == 1 && edited.files[0].reason.find("changed") != std::string::npos);

    settings.textures.defaults.quality = engine::CookQuality::normal; // a setting: both files
    const cook::CookPlan resettled = cook::planCook(names, settings);
    CHECK(resettled.stale() == 2 && resettled.files[1].reason.find("cooked as format=BC5 quality=fast") != std::string::npos);

    // A cooked file that isn't KTX2, and one cooked before the source metadata: both stale.
    std::ofstream(dir / "plan_cooked" / "t" / "b_nor.tga@linear.ktx2", std::ios::trunc) << "garbage";
    const cook::CookPlan broken = cook::planCook(names, settings);
    CHECK(broken.files.size() == 2 && !broken.files[1].current() && broken.files[1].reason.find("ktx2") != std::string::npos);

    // planAll (cookDirectory's): everything, with one setting.
    const cook::CookPlan all = cook::planAll(names, {});
    CHECK(all.files.size() == 2 && all.stale() == 2);
}

void writeBytes(const std::filesystem::path& path, const std::vector<u8>& bytes) {
    std::ofstream(path, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// Pack files: the writer and the engine's reader agree; the reader refuses what's broken; and in
// packed mode a DecodeContext reads files, cooked images and a glTF's external buffer from them.
void testPacks(const std::filesystem::path& dir) {
    namespace pack = assets::pack;
    const std::filesystem::path root = dir / "packs";
    std::filesystem::create_directories(root / "src" / "sub");
    std::ofstream(root / "src" / "a.txt") << "hello";
    std::ofstream(root / "src" / "sub" / "b.bin") << std::string(1000, 'b');
    std::ofstream(root / "src" / "empty") << "";

    const auto written = cook::writePack(root / "one.pack", {{"sub/b.bin", root / "src" / "sub" / "b.bin"}, {"a.txt", root / "src" / "a.txt"}, {"empty", root / "src" / "empty"}});
    CHECK(written && written->entries == 3 && written->bytes == std::filesystem::file_size(root / "one.pack"));
    const auto opened = pack::Pack::open(root / "one.pack");
    CHECK(opened.has_value());
    if (opened) {
        CHECK(opened->entries().size() == 3 && opened->entries()[0].name == "a.txt" && opened->entries()[2].name == "sub/b.bin"); // sorted
        for (const pack::Entry& entry : opened->entries()) {
            CHECK(entry.offset % pack::kAlignment == 0);
        }
        const auto b = opened->read(*opened->find("sub/b.bin"));
        CHECK(b && b->size() == 1000 && (*b)[999] == 'b');
        CHECK(opened->find("empty") != nullptr && opened->read(*opened->find("empty"))->empty());
        CHECK(opened->find("nope") == nullptr && opened->find("a.tx") == nullptr);
    }
    CHECK(!cook::writePack(root / "dup.pack", {{"x", root / "src" / "a.txt"}, {"x", root / "src" / "empty"}}).has_value());
    CHECK(!cook::writePack(root / "unnamed.pack", {{"", root / "src" / "a.txt"}}).has_value());
    CHECK(!cook::writePack(root / "missing.pack", {{"m", root / "src" / "none"}}).has_value() && !std::filesystem::exists(root / "missing.pack"));

    // Broken packs: every truncation, and each header field wrong.
    const std::vector<u8> good = readAll(root / "one.pack");
    const auto opens = [&](const std::vector<u8>& bytes) {
        writeBytes(root / "broken.pack", bytes);
        return pack::Pack::open(root / "broken.pack").has_value();
    };
    CHECK(opens(good));
    bool truncations_refused = true;
    for (usize size = 0; size < good.size(); ++size) {
        truncations_refused = truncations_refused && !opens(std::vector<u8>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size)));
    }
    CHECK(truncations_refused);
    const auto corrupt = [&](usize at, u8 value) {
        std::vector<u8> bytes = good;
        bytes[at] = value;
        return !opens(bytes);
    };
    CHECK(corrupt(0, 'X'));   // magic
    CHECK(corrupt(8, 2));     // version
    CHECK(corrupt(12, 9));    // entry count
    CHECK(corrupt(16, 1));    // index offset
    CHECK(corrupt(24, 200));  // index size
    u64 index_offset = 0;
    std::memcpy(&index_offset, good.data() + 16, 8);
    CHECK(corrupt(index_offset, 3));      // the first entry's offset: misaligned
    CHECK(corrupt(index_offset + 20, 'z')); // the first name ("a.txt" -> "z.txt"): out of order

    // Two packs with one name: the first by file name is read, and it's listed.
    std::filesystem::create_directories(root / "set");
    std::ofstream(root / "src" / "other.txt") << "other";
    CHECK(cook::writePack(root / "set" / "1.pack", {{"a.txt", root / "src" / "a.txt"}}).has_value());
    CHECK(cook::writePack(root / "set" / "2.pack", {{"a.txt", root / "src" / "other.txt"}, {"two", root / "src" / "other.txt"}}).has_value());
    std::ofstream(root / "set" / "notes.txt") << "not a pack";
    const auto set = pack::PackSet::openDirectory(root / "set");
    CHECK((set && set->packs().size() == 2 && set->duplicates() == std::vector<std::string>{"a.txt"}));
    CHECK((set && set->read("a.txt").value_or(std::vector<u8>{}) == std::vector<u8>{'h', 'e', 'l', 'l', 'o'} && set->read("two").has_value()));
    CHECK(set && !set->read("three").has_value() && set->read("three").error().find("none of the packs") != std::string::npos);
    CHECK(!pack::PackSet::openDirectory(root / "nowhere").has_value());

    // Packed mode: a glTF, its .bin and its texture's cooked file, by name, from one pack.
    const std::filesystem::path game = root / "game";
    std::filesystem::create_directories(game / "models");
    testing::writeModel(game / "models", 0); // m0.gltf, m0.bin, uses t0.tga
    testing::writeTga(game / "models" / "t0.tga", 32, 5);
    const assets::AssetNames names = *assets::AssetNames::make({.source_root = game, .cooked_root = root / "cooked"});
    const std::filesystem::path cooked = *names.cooked("models/t0.tga", "srgb");
    CHECK(cook::cookFile(game / "models" / "t0.tga", cooked, {.quality = cook::CookQuality::Fast}).has_value());
    CHECK(cook::writePack(root / "game_packs" / "base.pack", {{"models/m0.gltf", game / "models" / "m0.gltf"}, {"models/m0.bin", game / "models" / "m0.bin"},
                                                              {cooked.lexically_relative(root / "cooked").generic_string(), cooked}})
              .has_value());
    std::filesystem::remove_all(game); // no sources: only the pack
    auto packs = pack::PackSet::openDirectory(root / "game_packs");
    CHECK(packs.has_value());
    const auto files = std::make_shared<const assets::PackedFiles>(assets::PackedFiles{names, packs ? std::make_shared<const pack::PackSet>(std::move(*packs)) : nullptr, {}});
    {
        assets::DecodeContext context({names.source("models/m0.gltf"), ""}, files);
        const auto gltf = assets::loaders::decodeGltf(context);
        CHECK(gltf.has_value() && gltf->meshes.size() == 1 && gltf->images.size() == 1);
        if (gltf && gltf->images.size() == 1) {
            assets::DecodeContext image(gltf->images[0].file, files);
            const auto pixels = assets::loaders::decodeImageFile(image);
            CHECK(pixels && pixels->format == SG_PIXELFORMAT_BC7_SRGBA && pixels->width == 32);
            assets::DecodeContext linear({gltf->images[0].file, "linear"}, files); // never cooked linear: no fallback
            const auto missing = assets::loaders::decodeImageFile(linear);
            CHECK(!missing && missing.error().find("t0.tga@linear.ktx2") != std::string::npos);
        }
        assets::DecodeContext outside({root / "elsewhere.png", ""}, files);
        CHECK(!outside.readFile(outside.file()).has_value());
    }
    const auto none = std::make_shared<const assets::PackedFiles>(assets::PackedFiles{names, nullptr, "pack: there are none"});
    assets::DecodeContext without({names.source("models/m0.gltf"), ""}, none);
    CHECK(!without.readFile(without.file()).has_value() && without.readFile(without.file()).error().find("there are none") != std::string::npos);
}

void testCookFiles(const std::filesystem::path& dir) {
    const std::filesystem::path root = dir / "res";
    std::filesystem::create_directories(root / "nested");
    std::filesystem::create_directories(root / ".hidden");
    testing::writeTga(root / "a.tga", 64, 1);
    testing::writeTga(root / "nested" / "b.tga", 128, 2);
    testing::writeTga(root / "nested" / "c.tga", 32, 3);
    testing::writeTga(root / ".hidden" / "skipped.tga", 32, 4);
    std::ofstream(root / "broken.png") << "not a png";
    std::ofstream(root / "notes.txt") << "not an image";

    CHECK(cook::isSourceImage("x/Y.PNG"));
    CHECK(!cook::isSourceImage("x/y.ktx2"));
    const auto sources = cook::listSourceImages(root);
    CHECK(sources.size() == 4); // a, broken, nested/b, nested/c; not .hidden/, not notes.txt
    CHECK(sources.front() == "a.tga");

    // One file: its metadata names the source.
    const cook::CookSettings settings;
    const std::filesystem::path out = dir / "cooked";
    // The project's naming: here the default pattern, a tree mirroring the sources under out.
    const auto layout = [&](std::filesystem::path cooked_root, std::string pattern = "{path}@{variant}.ktx2") {
        return *assets::AssetNames::make({.source_root = root, .cooked_root = std::move(cooked_root), .cooked_name = std::move(pattern)});
    };
    const assets::AssetNames names = layout(out);
    const auto one = cook::cookFile(root / "a.tga", *cook::cookedPath(names, "a.tga", settings), settings);
    CHECK(one.has_value());
    CHECK(cook::cookedPath(names, "nested/b.tga", settings) == out / "nested" / "b.tga@srgb.ktx2");
    CHECK(cook::cookedPath(names, root / "a.tga", {.color_space = ColorSpace::Linear}) == out / "a.tga@linear.ktx2");
    CHECK(!cook::cookedPath(names, dir / "elsewhere.tga", settings)); // outside the source root
    if (one) {
        CHECK(std::filesystem::exists(one->output));
        CHECK(!std::filesystem::exists(std::filesystem::path(one->output).concat(".tmp")));
        CHECK(one->source_bytes == std::filesystem::file_size(root / "a.tga"));
        CHECK(one->output_bytes == std::filesystem::file_size(one->output));
        const std::vector<u8> file = readAll(one->output);
        CHECK(std::memcmp(file.data(), ktx2::kIdentifier.data(), 12) == 0);
        CHECK(read32(file, 12) == 146); // VK_FORMAT_BC7_SRGB_BLOCK
        const std::string text(file.begin(), file.end());
        CHECK(text.find("gameengine.source.fnv1a64") != std::string::npos);
        CHECK(text.find((root / "a.tga").generic_string()) != std::string::npos);
    }
    CHECK(!cook::cookFile(root / "broken.png", out / "broken.ktx2", settings).has_value());
    CHECK(!cook::cookFile(root / "missing.png", out / "missing.ktx2", settings).has_value());
    CHECK(!std::filesystem::exists(out / "broken.ktx2"));

    // The whole directory, on several threads and on one: the same files, the same bytes.
    const cook::CookSummary many = cook::cookDirectory(layout(dir / "many"), settings, 4);
    const cook::CookSummary single = cook::cookDirectory(layout(dir / "single"), settings, 1);
    CHECK(many.cooked.size() == 3);
    CHECK(many.failed.size() == 1);
    CHECK(!many.failed.empty() && many.failed.front().first == "broken.png");
    CHECK(single.cooked.size() == 3);
    for (const char* name : {"a.tga@srgb.ktx2", "nested/b.tga@srgb.ktx2", "nested/c.tga@srgb.ktx2"}) {
        CHECK(std::filesystem::exists(dir / "many" / name));
        CHECK(readAll(dir / "many" / name) == readAll(dir / "single" / name));
    }
    CHECK(!std::filesystem::exists(dir / "many" / ".hidden"));

    // Next to the sources: the cooked root is the source root. A second cook doesn't pick the
    // cooked files up as sources (they aren't images the cooker reads).
    const cook::CookSummary beside = cook::cookDirectory(layout(root, "{dir}/{stem}.{variant}.ktx2"), settings);
    CHECK(beside.cooked.size() == 3);
    CHECK(std::filesystem::exists(root / "a.srgb.ktx2") && std::filesystem::exists(root / "nested/b.srgb.ktx2"));
    CHECK(cook::listSourceImages(root).size() == 4);

    // A flat pattern gives nested/b.tga and a second b.tga one name: the later one fails alone.
    std::filesystem::create_directories(root / "other");
    testing::writeTga(root / "other" / "b.tga", 32, 4);
    const cook::CookSummary flat = cook::cookDirectory(layout(dir / "flat", "{stem}_{variant}.ktx2"), settings);
    CHECK(flat.cooked.size() == 3);
    CHECK(flat.failed.size() == 2); // broken.png, and the second b.tga
    bool collided = false;
    for (const auto& [source, error] : flat.failed) {
        collided = collided || (source == "other/b.tga" && error.find("nested/b.tga") != std::string::npos);
    }
    CHECK(collided);
    std::filesystem::remove_all(root / "other");

    // An empty directory cooks nothing and fails nothing.
    std::filesystem::create_directories(dir / "empty");
    const cook::CookSummary none = cook::cookDirectory(*assets::AssetNames::make({.source_root = dir / "empty", .cooked_root = dir / "none"}), settings);
    CHECK(none.cooked.empty() && none.failed.empty());
}

} // namespace

int main(int argc, char** argv) {
    initLog(1024 * 1024);
    std::optional<std::filesystem::path> fixtures;
    bool update_fixtures = false;
    for (int i = 1; i + 1 < argc; ++i) {
        const std::string_view flag = argv[i];
        if (flag == "--fixtures" || flag == "--update-fixtures") {
            fixtures = argv[i + 1];
            update_fixtures = flag == "--update-fixtures";
        }
    }
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("cooker_test_" + std::to_string(getpid()));
    std::filesystem::remove_all(dir);

    std::printf("cooker_test: encoders\n");
    testBc7();
    testBc4Bc5();
    testEncoderErrors();
    testCookedFormat();
    std::printf("cooker_test: KTX2 layout\n");
    testKtx2Layout();
    testKtx2Rejects();
    testKtx2Read();
    if (fixtures) {
        std::printf("cooker_test: fixtures in %s\n", fixtures->string().c_str());
        testFixtures(*fixtures, update_fixtures);
    }
    std::printf("cooker_test: files\n");
    testCookFiles(dir);
    testFreshness(dir);
    std::printf("cooker_test: the incremental cook (plan)\n");
    testMatchName();
    testTextureSettings();
    testPlan(dir);
    std::printf("cooker_test: packs\n");
    testPacks(dir);

    std::filesystem::remove_all(dir);
    std::printf("cooker_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
