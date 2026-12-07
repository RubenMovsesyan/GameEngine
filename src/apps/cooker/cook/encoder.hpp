#pragma once

#include <apps/cooker/cook_settings.hpp>

#include <common.h>

#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cooker::cook {

// One mip level of tightly packed RGBA8 (4 bytes a pixel, row-major, no row padding): what an
// encoder compresses. sRGB or linear as decoded; the encoder only uses that to pick its error
// weights.
struct RgbaLevel {
        u32 width = 0;
        u32 height = 0;
        std::span<const u8> pixels;
};

// A block-compression library. Adding one (ISPC, Compressonator, NVTT, ...) means a new
// EncoderId, a file implementing these three functions, and a line in encoder.cpp's table --
// mip building, the KTX2 writer and the cook itself don't change.
//
// encode() must be safe to call from several threads at once (the cook runs one texture per
// worker), and deterministic: the same input gives the same bytes.
struct Encoder {
        EncoderId id;
        std::string_view name;
        // Bump whenever the encoder's output for the same input and settings changes (a library
        // update, new parameters): cooked files record it, so they can be re-cooked.
        u32 version;
        bool (*supports)(TextureFormat format);
        // Compresses one level into whole 4x4 blocks, row-major; edge blocks of a level whose
        // size isn't a multiple of 4 repeat the last row / column. Returns exactly
        // ktx2::levelByteSize() bytes for the format, or an error.
        std::expected<std::vector<u8>, std::string> (*encode)(const RgbaLevel& level, TextureFormat format, const CookSettings& settings);
};

// The encoder for `id`. Every EncoderId has one.
const Encoder& encoder(EncoderId id);

// Copies the 4x4 block at block coordinates (block_x, block_y) out of `level` into `out` (16
// RGBA8 pixels, row-major), repeating the last row / column past the level's edge. For
// encoders that compress block by block.
void fetchBlock(const RgbaLevel& level, u32 block_x, u32 block_y, u8 (&out)[64]);

} // namespace cooker::cook
