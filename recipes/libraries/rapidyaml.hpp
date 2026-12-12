#pragma once

// rapidyaml v0.16 (MIT), with the c4core it bundles (MIT): YAML for the project config
// (roadmap/project-config.md). Include <ryml.hpp> (and <ryml_std.hpp> for std::string).
// Built with its defaults: no RYML_* defines.

#include "../library.hpp"

namespace gameengine::lib {

inline LibrarySpec rapidyaml() {
    return {
        .name = "rapidyaml",
        .externals = {"rapidyaml/src", "rapidyaml/ext/c4core.src"},
        .sources = {
            "external/rapidyaml/src/c4/yml/common.cpp",
            "external/rapidyaml/src/c4/yml/emit_buf.cpp",
            "external/rapidyaml/src/c4/yml/emit_file.cpp",
            "external/rapidyaml/src/c4/yml/node_type.cpp",
            "external/rapidyaml/src/c4/yml/parse.cpp",
            "external/rapidyaml/src/c4/yml/reference_resolver.cpp",
            "external/rapidyaml/src/c4/yml/scalar_style.cpp",
            "external/rapidyaml/src/c4/yml/tag.cpp",
            "external/rapidyaml/src/c4/yml/tree.cpp",
            "external/rapidyaml/src/c4/yml/version.cpp",
            "external/rapidyaml/ext/c4core.src/c4/base64.cpp",
            "external/rapidyaml/ext/c4core.src/c4/error.cpp",
            "external/rapidyaml/ext/c4core.src/c4/format.cpp",
            "external/rapidyaml/ext/c4core.src/c4/language.cpp",
            "external/rapidyaml/ext/c4core.src/c4/memory_util.cpp",
            "external/rapidyaml/ext/c4core.src/c4/utf.cpp",
            "external/rapidyaml/ext/c4core.src/c4/version.cpp",
        },
    };
}

} // namespace gameengine::lib
