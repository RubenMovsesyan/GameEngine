#pragma once

#include <apps/cooker/cook/encoder.hpp>

// The bc7enc_rdo encoder (external/bc7enc_rdo, MIT or public domain): bc7enc for BC7, rgbcx for
// BC4 and BC5. Plain C++, no ISPC; the library's RDO (rate-distortion) post-pass isn't used
// yet -- it only pays off once files are Zstd-compressed.
namespace cooker::cook::bc7enc_rdo {

bool supports(TextureFormat format);

std::expected<std::vector<u8>, std::string> encode(const RgbaLevel& level, TextureFormat format, const CookSettings& settings);

} // namespace cooker::cook::bc7enc_rdo
