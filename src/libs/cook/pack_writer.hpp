#pragma once

// Writes pack files (the engine's assets/pack.hpp: the layout, and the reader). The packager's
// `package` calls it once per pack.

#include <common.h>

#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace cook {

struct PackInput {
        std::string name;           // the entry's name: an asset name, '/' between directories
        std::filesystem::path file; // where its bytes are now
};

struct PackWritten {
        std::size_t entries = 0;
        u64 bytes = 0; // the pack file's size
};

// Writes `inputs` into one pack at `output`, sorted by name, through a temporary file and a
// rename. Each file is copied in pieces, never whole in memory. An error for an empty or
// repeated name, or a file that can't be read.
std::expected<PackWritten, std::string> writePack(const std::filesystem::path& output, std::vector<PackInput> inputs);

} // namespace cook
