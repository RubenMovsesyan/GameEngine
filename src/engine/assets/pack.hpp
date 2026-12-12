#pragma once

// Pack files: many assets in one file, each found by its name through an index -- what a
// packaged game reads in AssetMode::Packed (assets.mode: packed). The packager writes them
// (src/libs/cook/pack_writer.hpp); the definitions here are shared by both sides. See
// docs/assets/pack.html.
//
// File layout, little-endian:
//   0   magic, 8 bytes: "GEPACK" 0x00 0x00
//   8   u32 version (kVersion)
//   12  u32 entry count
//   16  u64 index offset
//   24  u64 index size, in bytes
//   32  the entries' bytes, each starting at a multiple of kAlignment, in index order
//   the index: per entry, sorted by name (bytewise, no two equal):
//       u64 offset, u64 size, u32 name length, the name (UTF-8, no NUL; '/' between directories)
//
// An entry's name is an asset name, relative to assets.source ("models/bust.glb"); a cooked
// texture is its cooked file's name relative to assets.cooked.dir
// ("textures/wood.png@srgb.ktx2"), so one source can have a file per colour space.

#include <common.h>

#include <array>
#include <bit>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace assets::pack {

static_assert(std::endian::native == std::endian::little, "pack fields are little-endian; byte-swap on a big-endian host");

inline constexpr std::array<u8, 8> kMagic = {'G', 'E', 'P', 'A', 'C', 'K', 0, 0};
inline constexpr u32 kVersion = 1;
inline constexpr u64 kHeaderSize = 32;
inline constexpr u64 kAlignment = 16;

struct Entry {
        std::string name;
        u64 offset = 0; // from the start of the file
        u64 size = 0;
};

// The index of a pack whose first kHeaderSize bytes are `header`, whose index bytes are `index`
// (read from where the header says) and which is `file_size` bytes long. Checks the magic, the
// version, that the index is where the header says and well formed, that the names are sorted,
// unique and non-empty, and that every entry lies in the data area, aligned. Never throws.
std::expected<std::vector<Entry>, std::string> parseIndex(std::span<const u8> header, std::span<const u8> index, u64 file_size);

// Where the index is, from a header already checked by parseIndex's rules for the magic and
// version: {offset, size}. An error for a header that isn't a pack's.
std::expected<std::pair<u64, u64>, std::string> indexRange(std::span<const u8> header, u64 file_size);

// An open pack file: its index in memory, each entry read when asked. read() is safe from any
// number of threads at once (positioned reads on one descriptor). Move-only.
class Pack {
    public:
        static std::expected<Pack, std::string> open(const std::filesystem::path& file);

        Pack(Pack&& other) noexcept;
        Pack& operator=(Pack&& other) noexcept;
        Pack(const Pack&) = delete;
        Pack& operator=(const Pack&) = delete;
        ~Pack();

        const std::filesystem::path& file() const { return m_file; }
        std::span<const Entry> entries() const { return m_entries; }
        // The entry called `name`; nullptr if there's none.
        const Entry* find(std::string_view name) const;
        std::expected<std::vector<u8>, std::string> read(const Entry& entry) const;

    private:
        Pack() = default;

        std::filesystem::path m_file;
        int m_fd = -1;
        std::vector<Entry> m_entries; // sorted by name
};

// Every pack file (*.pack) in a directory, opened: what AssetMode::Packed reads from. A name in
// two packs is read from the first in file-name order (the packager never writes such a set);
// duplicates() lists it.
class PackSet {
    public:
        // An error for a directory that isn't one, or a pack that doesn't open.
        static std::expected<PackSet, std::string> openDirectory(const std::filesystem::path& dir);

        const std::filesystem::path& directory() const { return m_directory; }
        std::span<const Pack> packs() const { return m_packs; }
        const std::vector<std::string>& duplicates() const { return m_duplicates; }

        bool contains(std::string_view name) const;
        // The entry's bytes; an error naming the directory for a name no pack has.
        std::expected<std::vector<u8>, std::string> read(std::string_view name) const;

    private:
        std::filesystem::path m_directory;
        std::vector<Pack> m_packs;
        std::vector<std::string> m_duplicates;
};

} // namespace assets::pack
