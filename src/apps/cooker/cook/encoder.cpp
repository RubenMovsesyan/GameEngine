#include <apps/cooker/cook/bc7enc_rdo_encoder.hpp>
#include <apps/cooker/cook/encoder.hpp>

#include <algorithm>
#include <array>
#include <cstring>

namespace cooker::cook {

namespace {

// Indexed by EncoderId.
constexpr std::array<Encoder, 1> kEncoders = {{
    {EncoderId::Bc7encRdo, "bc7enc_rdo", 1, bc7enc_rdo::supports, bc7enc_rdo::encode},
}};
static_assert(kEncoders.size() == kEncoderNames.size());

} // namespace

const Encoder& encoder(EncoderId id) {
    return kEncoders[static_cast<std::size_t>(id)];
}

void fetchBlock(const RgbaLevel& level, u32 block_x, u32 block_y, u8 (&out)[64]) {
    for (u32 y = 0; y < 4; ++y) {
        const u32 source_y = std::min(block_y * 4 + y, level.height - 1);
        for (u32 x = 0; x < 4; ++x) {
            const u32 source_x = std::min(block_x * 4 + x, level.width - 1);
            std::memcpy(&out[(y * 4 + x) * 4], &level.pixels[(usize{source_y} * level.width + source_x) * 4], 4);
        }
    }
}

} // namespace cooker::cook
