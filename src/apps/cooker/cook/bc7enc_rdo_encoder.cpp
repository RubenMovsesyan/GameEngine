#include <apps/cooker/cook/bc7enc_rdo_encoder.hpp>

#include <engine/assets/ktx2.hpp>

#include <bc7enc.h>
#include <rgbcx.h>

#include <mutex>

namespace cooker::cook::bc7enc_rdo {

namespace {

// Both libraries build global tables once; neither init is thread-safe, so they run exactly
// once, before the first encode on any thread.
void initOnce() {
    static std::once_flag once;
    std::call_once(once, [] {
        bc7enc_compress_block_init();
        rgbcx::init(rgbcx::bc1_approx_mode::cBC1Ideal);
    });
}

bc7enc_compress_block_params bc7Params(const CookSettings& settings) {
    bc7enc_compress_block_params params;
    bc7enc_compress_block_params_init(&params); // all modes, all 64 partitions, uber level 0
    switch (settings.quality) {
        case CookQuality::Fast:
            params.m_max_partitions = 16;
            params.m_uber_level = 0;
            break;
        case CookQuality::Normal:
            params.m_uber_level = 1;
            break;
        case CookQuality::High:
            params.m_uber_level = BC7ENC_MAX_UBER_LEVEL;
            break;
    }
    // Colour is judged the way eyes judge it (green counts most); data channel by channel.
    if (settings.color_space == assets::loaders::ColorSpace::Srgb) {
        bc7enc_compress_block_params_init_perceptual_weights(&params);
    } else {
        bc7enc_compress_block_params_init_linear_weights(&params);
    }
    return params;
}

sg_pixel_format sokolFormat(TextureFormat format) {
    switch (format) {
        case TextureFormat::BC7:
            return SG_PIXELFORMAT_BC7_RGBA; // only the block size matters here, not sRGB
        case TextureFormat::BC5:
            return SG_PIXELFORMAT_BC5_RG;
        case TextureFormat::BC4:
            return SG_PIXELFORMAT_BC4_R;
        case TextureFormat::RGBA8:
            break;
    }
    return SG_PIXELFORMAT_NONE;
}

} // namespace

bool supports(TextureFormat format) {
    return format == TextureFormat::BC7 || format == TextureFormat::BC5 || format == TextureFormat::BC4;
}

std::expected<std::vector<u8>, std::string> encode(const RgbaLevel& level, TextureFormat format, const CookSettings& settings) {
    if (!supports(format)) {
        return std::unexpected("bc7enc_rdo can't encode " + std::string(kTextureFormatNames[static_cast<std::size_t>(format)]));
    }
    if (level.width == 0 || level.height == 0 || level.pixels.size() != usize{level.width} * level.height * 4) {
        return std::unexpected("bc7enc_rdo: level is empty or its pixel count doesn't match its size");
    }
    initOnce();

    const assets::ktx2::FormatInfo info = *assets::ktx2::formatInfo(sokolFormat(format));
    const u32 blocks_x = (level.width + 3) / 4;
    const u32 blocks_y = (level.height + 3) / 4;
    std::vector<u8> out(assets::ktx2::levelByteSize(info, level.width, level.height));

    const bc7enc_compress_block_params bc7 = bc7Params(settings);
    const bool hq = settings.quality != CookQuality::Fast;
    u8 block[64];
    for (u32 by = 0; by < blocks_y; ++by) {
        for (u32 bx = 0; bx < blocks_x; ++bx) {
            fetchBlock(level, bx, by, block);
            u8* dst = &out[(usize{by} * blocks_x + bx) * info.block_bytes];
            switch (format) {
                case TextureFormat::BC7:
                    bc7enc_compress_block(dst, block, &bc7);
                    break;
                case TextureFormat::BC5: // R and G
                    hq ? rgbcx::encode_bc5_hq(dst, block, 0, 1, 4) : rgbcx::encode_bc5(dst, block, 0, 1, 4);
                    break;
                case TextureFormat::BC4: // R
                    hq ? static_cast<void>(rgbcx::encode_bc4_hq(dst, block, 4)) : rgbcx::encode_bc4(dst, block, 4);
                    break;
                case TextureFormat::RGBA8:
                    break;
            }
        }
    }
    return out;
}

} // namespace cooker::cook::bc7enc_rdo
