#pragma once

#include <common.h>
#include <sokol_gfx.h>

#include <expected>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace cooker::cook {

// A 2D texture ready to write: every mip level already in `format`'s final bytes.
struct Ktx2Texture {
        sg_pixel_format format = SG_PIXELFORMAT_NONE; // one of assets::ktx2::kFormats
        u32 width = 0;
        u32 height = 0;
        // levels[0] is full size, each next one half (min 1) -- ktx2::levelByteSize() bytes each.
        std::vector<std::vector<u8>> levels;
        // Key/value metadata (KTX2's KVD block), e.g. {"gameengine.source", "res/wood.png"}.
        // Keys must not start with "KTX" or "ktx" (reserved); "KTXwriter" is added here.
        std::vector<std::pair<std::string, std::string>> metadata;
};

// The whole .ktx2 file in memory: header, level index, data format descriptor, key/value data,
// then the levels smallest first, each aligned (assets::ktx2 has the layout). No
// supercompression yet. Fails on an unknown format, a wrong level count or size, or a
// reserved metadata key -- never writes a file a reader would reject.
std::expected<std::vector<u8>, std::string> encodeKtx2(const Ktx2Texture& texture);

// encodeKtx2(), then writes it to `path` (creating its directories) through a temporary file
// and a rename, so a reader never sees half a file.
std::expected<void, std::string> writeKtx2(const Ktx2Texture& texture, const std::filesystem::path& path);

} // namespace cooker::cook
