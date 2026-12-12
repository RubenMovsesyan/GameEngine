#pragma once

// bc7enc_rdo (MIT or public domain): the cooker's BC7/BC4/BC5 encoders and decoders. Tools
// only, never in a game. Its bc7e.ispc (Apache-2.0) and LodePNG are not compiled.

#include "../library.hpp"

namespace gameengine::lib {

inline LibrarySpec bc7encRdo() {
    return {
        .name = "bc7enc_rdo",
        .externals = {"bc7enc_rdo"},
        .sources = {
            "external/bc7enc_rdo/bc7enc.cpp",    // BC7
            "external/bc7enc_rdo/rgbcx.cpp",     // BC1-5 (we use BC4, BC5), and their decoders
            "external/bc7enc_rdo/bc7decomp.cpp", // BC7 back to RGBA, to measure the error
        },
    };
}

} // namespace gameengine::lib
