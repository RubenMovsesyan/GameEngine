#pragma once

#include <common.h>
#include <sokol_gfx.h>

#include <expected>
#include <span>
#include <string>
#include <vector>

namespace cooker::cook {

// Cooked level -> RGBA8, on the CPU, for measuring what a cook lost (the GPU decodes for
// display). `blocks` is one level of `format` (a KTX2 format: RGBA8/SRGB8A8 are copied, BC4,
// BC5, BC7 decoded with bc7enc_rdo's decoders), width x height texels. Channels the format
// doesn't store come back 0 (alpha 255). Any thread.
std::expected<std::vector<u8>, std::string> decodeLevel(sg_pixel_format format, std::span<const u8> blocks, u32 width, u32 height);

// How many of R, G, B, A `format` stores: 1 for BC4, 2 for BC5, 4 otherwise -- the channels
// worth comparing.
u32 storedChannels(sg_pixel_format format);

// Peak signal-to-noise ratio in dB between two RGBA8 images of the same size, over their first
// `channels` channels. Higher is closer: identical is +infinity; ~40 dB is hard to tell apart,
// under ~30 dB artefacts show.
double psnr(std::span<const u8> a, std::span<const u8> b, u32 channels);

} // namespace cooker::cook
