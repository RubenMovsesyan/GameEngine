#pragma once

// KTX 2.0 (Khronos texture container) definitions: the file layout and the pixel formats the
// engine reads (parse(), below) and the cooker writes (src/libs/cook/ktx2_writer.hpp). They
// live in the engine because the engine is what loads cooked textures at run time; the cooker
// writes against the same definitions so the two can't drift. See docs/assets/ktx2.html.
//
// Spec: https://registry.khronos.org/KTX/specs/2.0/ktxspec.v2.html. All fields little-endian.

#include <common.h>
#include <sokol_gfx.h>

#include <algorithm>
#include <array>
#include <bit>
#include <expected>
#include <filesystem>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace assets::ktx2 {

static_assert(std::endian::native == std::endian::little, "KTX2 fields are little-endian; byte-swap on a big-endian host");

inline constexpr std::array<u8, 12> kIdentifier = {0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n'};

// File layout, in order (byte offsets from the start of the file):
//
//   0   identifier (12 bytes)
//   12  Header (68 bytes: the fields of `Header` below, in order, with no padding -- serialize
//       them one by one, since the struct itself pads before its u64s)
//   80  level index: level_count x LevelIndex (24 bytes each), level 0 (largest) first
//       data format descriptor (DFD), 4-aligned
//       key/value data (KVD), 4-aligned
//       supercompression global data, 8-aligned (none for us)
//       mip levels, smallest (last) level first, each aligned to kLevelAlignment(format)
inline constexpr u64 kHeaderOffset = 12;
inline constexpr u64 kLevelIndexOffset = 80;
inline constexpr u64 kLevelIndexEntrySize = 24;

enum class Supercompression : u32 {
    None = 0,
    BasisLZ = 1,
    Zstd = 2,
    Zlib = 3,
};

struct Header {
        u32 vk_format = 0;
        u32 type_size = 1; // 1 for block-compressed and 8-bit formats
        u32 pixel_width = 0;
        u32 pixel_height = 0;
        u32 pixel_depth = 0; // 0: not a 3D texture
        u32 layer_count = 0; // 0: not an array
        u32 face_count = 1;  // 6 for a cube map
        u32 level_count = 0; // mip levels, level 0 = full size
        Supercompression supercompression = Supercompression::None;
        u32 dfd_byte_offset = 0;
        u32 dfd_byte_length = 0;
        u32 kvd_byte_offset = 0;
        u32 kvd_byte_length = 0;
        u64 sgd_byte_offset = 0;
        u64 sgd_byte_length = 0;
};

struct LevelIndex {
        u64 byte_offset = 0;
        u64 byte_length = 0;              // as stored (supercompressed, if any)
        u64 uncompressed_byte_length = 0; // after undoing supercompression
};

// Data Format Descriptor colour models (Khronos Data Format spec, khr_df_model_e).
enum class DfdModel : u8 {
    Rgbsda = 1, // uncompressed RGB(A)
    Bc4 = 131,
    Bc5 = 132,
    Bc7 = 134,
};

// One pixel format both sides understand: the sokol format, its VkFormat number (the value
// stored in Header::vk_format; written out so the Metal build needs no Vulkan headers) and its
// block shape. Uncompressed formats are 1x1 "blocks".
struct FormatInfo {
        sg_pixel_format format;
        u32 vk_format;
        u32 block_width;
        u32 block_height;
        u32 block_bytes;
        bool srgb;
        DfdModel model;
        std::string_view name;
};

inline constexpr std::array<FormatInfo, 6> kFormats = {{
    {SG_PIXELFORMAT_RGBA8, 37, 1, 1, 4, false, DfdModel::Rgbsda, "RGBA8"},       // VK_FORMAT_R8G8B8A8_UNORM
    {SG_PIXELFORMAT_SRGB8A8, 43, 1, 1, 4, true, DfdModel::Rgbsda, "SRGB8A8"},    // VK_FORMAT_R8G8B8A8_SRGB
    {SG_PIXELFORMAT_BC4_R, 139, 4, 4, 8, false, DfdModel::Bc4, "BC4_R"},         // VK_FORMAT_BC4_UNORM_BLOCK
    {SG_PIXELFORMAT_BC5_RG, 141, 4, 4, 16, false, DfdModel::Bc5, "BC5_RG"},      // VK_FORMAT_BC5_UNORM_BLOCK
    {SG_PIXELFORMAT_BC7_RGBA, 145, 4, 4, 16, false, DfdModel::Bc7, "BC7_RGBA"},  // VK_FORMAT_BC7_UNORM_BLOCK
    {SG_PIXELFORMAT_BC7_SRGBA, 146, 4, 4, 16, true, DfdModel::Bc7, "BC7_SRGBA"}, // VK_FORMAT_BC7_SRGB_BLOCK
}};

constexpr std::optional<FormatInfo> formatInfo(sg_pixel_format format) {
    for (const FormatInfo& info : kFormats) {
        if (info.format == format) {
            return info;
        }
    }
    return std::nullopt;
}

constexpr std::optional<FormatInfo> formatInfoFromVk(u32 vk_format) {
    for (const FormatInfo& info : kFormats) {
        if (info.vk_format == vk_format) {
            return info;
        }
    }
    return std::nullopt;
}

// Size of mip `level` of a width x height image.
constexpr u32 levelExtent(u32 extent, u32 level) {
    return level >= 32 ? 1u : std::max(1u, extent >> level);
}

// Bytes in one level of `width` x `height` pixels: whole blocks, rounded up at the edges.
constexpr u64 levelByteSize(const FormatInfo& info, u32 width, u32 height) {
    const u64 blocks_x = (u64{width} + info.block_width - 1) / info.block_width;
    const u64 blocks_y = (u64{height} + info.block_height - 1) / info.block_height;
    return blocks_x * blocks_y * info.block_bytes;
}

// Each level's data starts at a multiple of lcm(block bytes, 4) (the spec's mip padding).
constexpr u64 levelAlignment(const FormatInfo& info) {
    return std::lcm(u64{info.block_bytes}, u64{4});
}

// --- Reading ---------------------------------------------------------------------------------

// A parsed .ktx2 file: where everything is in the bytes it was parsed from. Holds no pixels.
struct View {
        struct Level {
                u64 offset = 0; // from the start of the file
                u64 size = 0;
                u32 width = 0;
                u32 height = 0;
        };
        FormatInfo format{};
        u32 width = 0;
        u32 height = 0;
        std::vector<Level> levels; // levels[0] is full size
        // The key/value data, in file order (sorted by key); values without their trailing NUL.
        std::vector<std::pair<std::string, std::string>> metadata;

        // The value of `key`, if the file has it.
        std::optional<std::string_view> value(std::string_view key) const;
};

// Checks a whole .ktx2 file against what the engine can load -- the files the cooker writes:
// a format from kFormats; 2D only (no depth, layers or faces); 1 to SG_MAX_MIPMAPS levels, no
// more than the full chain; no supercompression; every level in bounds, aligned, and exactly
// levelByteSize() long; the DFD and key/value ranges in bounds and well formed. Anything else
// is an error, in words. Never throws, never reads outside `bytes`. Any thread.
std::expected<View, std::string> parse(std::span<const u8> bytes);

using Metadata = std::vector<std::pair<std::string, std::string>>;

// The value of `key` in `metadata`, if it's there.
std::optional<std::string_view> findValue(std::span<const std::pair<std::string, std::string>> metadata, std::string_view key);

// Only the key/value data of the .ktx2 file `file`: its header and KVD are read, not its levels,
// so it's cheap to call on every cooked file (the packager's incremental cook). Checks the
// identifier and that the KVD is in the file and well formed; not that the rest would parse.
std::expected<Metadata, std::string> readMetadata(const std::filesystem::path& file);

} // namespace assets::ktx2
