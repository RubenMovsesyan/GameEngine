#include <engine/assets/ktx2.hpp>

#include <cstring>
#include <fstream>

namespace assets::ktx2 {

namespace {

// Little-endian reads at a position already checked to be in bounds.
u32 read32(std::span<const u8> bytes, u64 at) {
    u32 value = 0;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}

u64 read64(std::span<const u8> bytes, u64 at) {
    u64 value = 0;
    std::memcpy(&value, bytes.data() + at, sizeof(value));
    return value;
}

// [offset, offset + length) lies inside a file of `size` bytes (no overflow).
bool inBounds(u64 offset, u64 length, u64 size) {
    return offset <= size && length <= size - offset;
}

std::string text(u64 value) {
    return std::to_string(value);
}

std::expected<std::vector<std::pair<std::string, std::string>>, std::string> keyValues(std::span<const u8> kvd) {
    std::vector<std::pair<std::string, std::string>> out;
    u64 at = 0;
    while (at < kvd.size()) {
        if (kvd.size() - at < 4) {
            return std::unexpected("ktx2: key/value data ends inside an entry's length");
        }
        const u32 length = read32(kvd, at);
        at += 4;
        if (length > kvd.size() - at) {
            return std::unexpected("ktx2: a key/value entry of " + text(length) + " bytes runs past the key/value data");
        }
        const std::string_view entry(reinterpret_cast<const char*>(kvd.data() + at), length);
        const std::size_t nul = entry.find('\0');
        if (nul == std::string_view::npos || nul == 0) {
            return std::unexpected("ktx2: a key/value entry has no key, or no NUL after it");
        }
        std::string_view value = entry.substr(nul + 1);
        if (!value.empty() && value.back() == '\0') {
            value.remove_suffix(1);
        }
        out.emplace_back(std::string(entry.substr(0, nul)), std::string(value));
        at += length;
        at = (at + 3) / 4 * 4; // padding: the last entry's may run to the end exactly
    }
    return out;
}

} // namespace

std::optional<std::string_view> findValue(std::span<const std::pair<std::string, std::string>> metadata, std::string_view key) {
    for (const auto& [k, v] : metadata) {
        if (k == key) {
            return v;
        }
    }
    return std::nullopt;
}

std::optional<std::string_view> View::value(std::string_view key) const {
    return findValue(metadata, key);
}

std::expected<Metadata, std::string> readMetadata(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::unexpected("ktx2: can't open " + file.string());
    }
    std::array<u8, kLevelIndexOffset> head{};
    in.read(reinterpret_cast<char*>(head.data()), head.size());
    if (in.gcount() != static_cast<std::streamsize>(head.size())) {
        return std::unexpected("ktx2: " + file.string() + " is shorter than a header");
    }
    if (std::memcmp(head.data(), kIdentifier.data(), kIdentifier.size()) != 0) {
        return std::unexpected("ktx2: " + file.string() + " is not a KTX 2.0 file (bad identifier)");
    }
    // kvdByteOffset and kvdByteLength: the 11th and 12th u32 of the header.
    const u32 kvd_offset = read32(head, kHeaderOffset + 4 * 11);
    const u32 kvd_length = read32(head, kHeaderOffset + 4 * 12);
    if (kvd_length == 0) {
        return Metadata{};
    }
    std::error_code error;
    const u64 size = std::filesystem::file_size(file, error);
    if (error || !inBounds(kvd_offset, kvd_length, size) || kvd_offset < kLevelIndexOffset) {
        return std::unexpected("ktx2: " + file.string() + ": the key/value data (" + text(kvd_length) + " bytes at " + text(kvd_offset) + ") is out of bounds");
    }
    std::vector<u8> kvd(kvd_length);
    in.seekg(kvd_offset);
    in.read(reinterpret_cast<char*>(kvd.data()), kvd_length);
    if (in.gcount() != static_cast<std::streamsize>(kvd_length)) {
        return std::unexpected("ktx2: can't read " + file.string());
    }
    return keyValues(kvd);
}

std::expected<View, std::string> parse(std::span<const u8> bytes) {
    const u64 size = bytes.size();
    if (size < kLevelIndexOffset) {
        return std::unexpected("ktx2: " + text(size) + " bytes is shorter than a header");
    }
    if (std::memcmp(bytes.data(), kIdentifier.data(), kIdentifier.size()) != 0) {
        return std::unexpected("ktx2: not a KTX 2.0 file (bad identifier)");
    }
    Header header;
    u64 at = kHeaderOffset;
    for (u32* field : {&header.vk_format, &header.type_size, &header.pixel_width, &header.pixel_height, &header.pixel_depth, &header.layer_count, &header.face_count, &header.level_count}) {
        *field = read32(bytes, at);
        at += 4;
    }
    header.supercompression = static_cast<Supercompression>(read32(bytes, at));
    at += 4;
    for (u32* field : {&header.dfd_byte_offset, &header.dfd_byte_length, &header.kvd_byte_offset, &header.kvd_byte_length}) {
        *field = read32(bytes, at);
        at += 4;
    }
    header.sgd_byte_offset = read64(bytes, at);
    header.sgd_byte_length = read64(bytes, at + 8);

    const std::optional<FormatInfo> info = formatInfoFromVk(header.vk_format);
    if (!info) {
        return std::unexpected("ktx2: VkFormat " + text(header.vk_format) + " is not one the engine loads");
    }
    if (header.type_size != 1) {
        return std::unexpected("ktx2: typeSize " + text(header.type_size) + " (1 for " + std::string(info->name) + ")");
    }
    if (header.pixel_width == 0 || header.pixel_height == 0) {
        return std::unexpected("ktx2: " + text(header.pixel_width) + "x" + text(header.pixel_height) + ": only 2D textures load");
    }
    if (header.pixel_depth != 0 || header.layer_count != 0 || header.face_count != 1) {
        return std::unexpected("ktx2: a 3D, array or cube texture (depth " + text(header.pixel_depth) + ", layers " + text(header.layer_count) + ", faces " + text(header.face_count) + "): only 2D textures load");
    }
    const u32 full_chain = static_cast<u32>(std::bit_width(std::max(header.pixel_width, header.pixel_height)));
    if (header.level_count == 0 || header.level_count > full_chain || header.level_count > SG_MAX_MIPMAPS) {
        return std::unexpected("ktx2: " + text(header.level_count) + " mip levels (1 to " + text(std::min<u32>(full_chain, SG_MAX_MIPMAPS)) + " for " + text(header.pixel_width) + "x" + text(header.pixel_height) + ")");
    }
    if (header.supercompression != Supercompression::None) {
        return std::unexpected("ktx2: supercompression scheme " + text(static_cast<u32>(header.supercompression)) + " (only none loads)");
    }
    if (header.sgd_byte_length != 0) {
        return std::unexpected("ktx2: supercompression global data with no supercompression");
    }
    const u64 index_end = kLevelIndexOffset + kLevelIndexEntrySize * header.level_count;
    if (index_end > size) {
        return std::unexpected("ktx2: the file ends inside its level index");
    }
    if (header.dfd_byte_length < 4 || !inBounds(header.dfd_byte_offset, header.dfd_byte_length, size) || header.dfd_byte_offset < index_end) {
        return std::unexpected("ktx2: the data format descriptor (" + text(header.dfd_byte_length) + " bytes at " + text(header.dfd_byte_offset) + ") is missing or out of bounds");
    }
    if (read32(bytes, header.dfd_byte_offset) != header.dfd_byte_length) {
        return std::unexpected("ktx2: the data format descriptor's own size disagrees with the header's");
    }
    if (header.kvd_byte_length != 0 && (!inBounds(header.kvd_byte_offset, header.kvd_byte_length, size) || header.kvd_byte_offset < index_end)) {
        return std::unexpected("ktx2: the key/value data (" + text(header.kvd_byte_length) + " bytes at " + text(header.kvd_byte_offset) + ") is out of bounds");
    }

    View view;
    view.format = *info;
    view.width = header.pixel_width;
    view.height = header.pixel_height;
    const u64 alignment = levelAlignment(*info);
    for (u32 level = 0; level < header.level_count; ++level) {
        const u64 entry = kLevelIndexOffset + kLevelIndexEntrySize * level;
        const LevelIndex index{read64(bytes, entry), read64(bytes, entry + 8), read64(bytes, entry + 16)};
        const u32 width = levelExtent(header.pixel_width, level);
        const u32 height = levelExtent(header.pixel_height, level);
        const u64 expected = levelByteSize(*info, width, height);
        if (index.byte_length != expected || index.uncompressed_byte_length != expected) {
            return std::unexpected("ktx2: level " + text(level) + " (" + text(width) + "x" + text(height) + ") holds " + text(index.byte_length) + " bytes (" + text(index.uncompressed_byte_length) + " uncompressed), expected " + text(expected));
        }
        if (!inBounds(index.byte_offset, index.byte_length, size) || index.byte_offset < index_end) {
            return std::unexpected("ktx2: level " + text(level) + " (" + text(index.byte_length) + " bytes at " + text(index.byte_offset) + ") is out of bounds");
        }
        if (index.byte_offset % alignment != 0) {
            return std::unexpected("ktx2: level " + text(level) + " at " + text(index.byte_offset) + " is not aligned to " + text(alignment));
        }
        view.levels.push_back({index.byte_offset, index.byte_length, width, height});
    }
    if (header.kvd_byte_length != 0) {
        auto metadata = keyValues(bytes.subspan(header.kvd_byte_offset, header.kvd_byte_length));
        if (!metadata) {
            return std::unexpected(metadata.error());
        }
        view.metadata = std::move(*metadata);
    }
    return view;
}

} // namespace assets::ktx2
