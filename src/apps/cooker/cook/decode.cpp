#include <apps/cooker/cook/decode.hpp>

#include <engine/assets/ktx2.hpp>

#include <bc7decomp.h>
#include <rgbcx.h>

#include <cmath>
#include <cstring>
#include <limits>

namespace cooker::cook {

std::expected<std::vector<u8>, std::string> decodeLevel(sg_pixel_format format, std::span<const u8> blocks, u32 width, u32 height) {
    const auto info = assets::ktx2::formatInfo(format);
    if (!info) {
        return std::unexpected("decode: not a cooked format");
    }
    if (blocks.size() != assets::ktx2::levelByteSize(*info, width, height)) {
        return std::unexpected("decode: level size doesn't match its extent");
    }
    std::vector<u8> out(usize{width} * height * 4);
    if (info->block_width == 1) { // RGBA8, SRGB8A8: already texels
        std::memcpy(out.data(), blocks.data(), out.size());
        return out;
    }
    const u32 blocks_x = (width + 3) / 4;
    const u32 blocks_y = (height + 3) / 4;
    for (u32 by = 0; by < blocks_y; ++by) {
        for (u32 bx = 0; bx < blocks_x; ++bx) {
            u8 texels[64];
            for (u32 i = 0; i < 16; ++i) { // what the decoders leave alone: R, G, B = 0, A = 255
                texels[i * 4 + 0] = texels[i * 4 + 1] = texels[i * 4 + 2] = 0;
                texels[i * 4 + 3] = 255;
            }
            const u8* block = &blocks[(usize{by} * blocks_x + bx) * info->block_bytes];
            switch (info->model) {
                case assets::ktx2::DfdModel::Bc7:
                    bc7decomp::unpack_bc7(block, reinterpret_cast<bc7decomp::color_rgba*>(texels));
                    break;
                case assets::ktx2::DfdModel::Bc5:
                    rgbcx::unpack_bc5(block, texels, 0, 1, 4);
                    break;
                case assets::ktx2::DfdModel::Bc4:
                    rgbcx::unpack_bc4(block, texels, 4);
                    break;
                case assets::ktx2::DfdModel::Rgbsda:
                    break;
            }
            for (u32 y = 0; y < 4 && by * 4 + y < height; ++y) {
                for (u32 x = 0; x < 4 && bx * 4 + x < width; ++x) {
                    std::memcpy(&out[((usize{by} * 4 + y) * width + bx * 4 + x) * 4], &texels[(y * 4 + x) * 4], 4);
                }
            }
        }
    }
    return out;
}

u32 storedChannels(sg_pixel_format format) {
    switch (format) {
        case SG_PIXELFORMAT_BC4_R:
            return 1;
        case SG_PIXELFORMAT_BC5_RG:
            return 2;
        default:
            return 4;
    }
}

double psnr(std::span<const u8> a, std::span<const u8> b, u32 channels) {
    double sum = 0.0;
    usize count = 0;
    for (usize i = 0; i + 3 < a.size() && i + 3 < b.size(); i += 4) {
        for (u32 c = 0; c < channels; ++c) {
            const double d = static_cast<double>(a[i + c]) - static_cast<double>(b[i + c]);
            sum += d * d;
            count++;
        }
    }
    if (count == 0 || sum == 0.0) {
        return std::numeric_limits<double>::infinity();
    }
    return 10.0 * std::log10(255.0 * 255.0 / (sum / static_cast<double>(count)));
}

} // namespace cooker::cook
