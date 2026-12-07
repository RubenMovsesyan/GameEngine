#include <apps/cooker/cook/ktx2_writer.hpp>

#include <engine/assets/ktx2.hpp>

#include <algorithm>
#include <fstream>
#include <system_error>

namespace cooker::cook {

namespace ktx2 = assets::ktx2;

namespace {

void put8(std::vector<u8>& out, u8 value) {
    out.push_back(value);
}
void put16(std::vector<u8>& out, u16 value) {
    out.push_back(static_cast<u8>(value));
    out.push_back(static_cast<u8>(value >> 8));
}
void put32(std::vector<u8>& out, u32 value) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<u8>(value >> (8 * i)));
    }
}
void put64(std::vector<u8>& out, u64 value) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<u8>(value >> (8 * i)));
    }
}
void padTo(std::vector<u8>& out, u64 alignment) {
    while (out.size() % alignment != 0) {
        out.push_back(0);
    }
}

// Khronos Data Format spec constants (khr_df.h), for the basic descriptor block.
constexpr u8 kPrimariesBt709 = 1;
constexpr u8 kTransferLinear = 1;
constexpr u8 kTransferSrgb = 2;
constexpr u8 kSampleLinear = 0x10; // channel-type qualifier: this sample ignores the transfer function
constexpr u8 kChannelAlpha = 15;   // RGBSDA alpha; also BC3/BC1A alpha

struct Sample {
        u16 bit_offset;
        u8 bit_length; // bits - 1
        u8 channel;    // channel id | qualifiers
        u32 upper;     // largest value the sample holds
};

// The basic data format descriptor: what a reader that only knows the DFD (not VkFormat) needs to
// interpret the texel blocks. One sample per channel; for block-compressed formats, one per
// encoded channel group, spanning the whole block.
std::vector<u8> dataFormatDescriptor(const ktx2::FormatInfo& info) {
    std::vector<Sample> samples;
    switch (info.model) {
        case ktx2::DfdModel::Rgbsda:
            samples = {
                {0, 7, 0, 255},  // R
                {8, 7, 1, 255},  // G
                {16, 7, 2, 255}, // B
                // Alpha is always linear, even in an sRGB format.
                {24, 7, static_cast<u8>(kChannelAlpha | (info.srgb ? kSampleLinear : 0)), 255},
            };
            break;
        case ktx2::DfdModel::Bc4:
            samples = {{0, 63, 0, 0xFFFFFFFF}};
            break;
        case ktx2::DfdModel::Bc5:
            samples = {{0, 63, 0, 0xFFFFFFFF}, {64, 63, 1, 0xFFFFFFFF}}; // red block, green block
            break;
        case ktx2::DfdModel::Bc7:
            samples = {{0, 127, 0, 0xFFFFFFFF}};
            break;
    }

    const u16 block_size = static_cast<u16>(24 + 16 * samples.size());
    std::vector<u8> dfd;
    put32(dfd, 4 + block_size); // dfdTotalSize, including itself
    put32(dfd, 0);              // vendorId 0 (Khronos), descriptorType 0 (basic)
    put16(dfd, 2);              // versionNumber: KDF 1.3
    put16(dfd, block_size);
    put8(dfd, static_cast<u8>(info.model));
    put8(dfd, kPrimariesBt709);
    put8(dfd, info.srgb ? kTransferSrgb : kTransferLinear);
    put8(dfd, 0); // flags: straight (not premultiplied) alpha
    put8(dfd, static_cast<u8>(info.block_width - 1));
    put8(dfd, static_cast<u8>(info.block_height - 1));
    put8(dfd, 0);                                 // block depth - 1
    put8(dfd, 0);                                 // 4th dimension - 1
    put8(dfd, static_cast<u8>(info.block_bytes)); // bytesPlane0
    for (int plane = 1; plane < 8; ++plane) {
        put8(dfd, 0);
    }
    for (const Sample& sample : samples) {
        put16(dfd, sample.bit_offset);
        put8(dfd, sample.bit_length);
        put8(dfd, sample.channel);
        put32(dfd, 0); // samplePosition0..3: the block's origin
        put32(dfd, 0); // sampleLower
        put32(dfd, sample.upper);
    }
    return dfd;
}

// Key/value data: entries sorted by key (the spec requires it), each a u32 length, the key, a NUL,
// the value (a NUL-terminated string here), then padding to 4.
std::expected<std::vector<u8>, std::string> keyValueData(std::vector<std::pair<std::string, std::string>> metadata) {
    for (const auto& [key, value] : metadata) {
        if (key.empty() || key.starts_with("KTX") || key.starts_with("ktx")) {
            return std::unexpected("ktx2: metadata key \"" + key + "\" is empty or reserved (KTX/ktx prefix)");
        }
        if (key.find('\0') != std::string::npos || value.find('\0') != std::string::npos) {
            return std::unexpected("ktx2: metadata \"" + key + "\" contains a NUL");
        }
    }
    metadata.emplace_back("KTXwriter", "GameEngine cooker");
    std::ranges::sort(metadata);
    if (std::ranges::adjacent_find(metadata, {}, &std::pair<std::string, std::string>::first) != metadata.end()) {
        return std::unexpected("ktx2: duplicate metadata key");
    }

    std::vector<u8> kvd;
    for (const auto& [key, value] : metadata) {
        put32(kvd, static_cast<u32>(key.size() + 1 + value.size() + 1));
        kvd.insert(kvd.end(), key.begin(), key.end());
        put8(kvd, 0);
        kvd.insert(kvd.end(), value.begin(), value.end());
        put8(kvd, 0);
        padTo(kvd, 4);
    }
    return kvd;
}

} // namespace

std::expected<std::vector<u8>, std::string> encodeKtx2(const Ktx2Texture& texture) {
    const std::optional<ktx2::FormatInfo> info = ktx2::formatInfo(texture.format);
    if (!info) {
        return std::unexpected("ktx2: unsupported pixel format " + std::to_string(texture.format));
    }
    if (texture.width == 0 || texture.height == 0) {
        return std::unexpected("ktx2: empty texture");
    }
    const u32 full_chain = static_cast<u32>(std::bit_width(std::max(texture.width, texture.height)));
    if (texture.levels.empty() || texture.levels.size() > full_chain) {
        return std::unexpected("ktx2: " + std::to_string(texture.levels.size()) + " levels for a " + std::to_string(texture.width) + "x" + std::to_string(texture.height) + " texture (1 to " + std::to_string(full_chain) + ")");
    }
    const u32 level_count = static_cast<u32>(texture.levels.size());
    for (u32 level = 0; level < level_count; ++level) {
        const u64 expected = ktx2::levelByteSize(*info, ktx2::levelExtent(texture.width, level), ktx2::levelExtent(texture.height, level));
        if (texture.levels[level].size() != expected) {
            return std::unexpected("ktx2: level " + std::to_string(level) + " holds " + std::to_string(texture.levels[level].size()) + " bytes, expected " + std::to_string(expected));
        }
    }

    const std::vector<u8> dfd = dataFormatDescriptor(*info);
    const auto kvd = keyValueData(texture.metadata);
    if (!kvd) {
        return std::unexpected(kvd.error());
    }

    // Where everything goes. The level index is 80 + 24n, a multiple of 8, so the DFD after it
    // is 4-aligned; the DFD is a multiple of 4, so the KVD is too.
    const u64 dfd_offset = ktx2::kLevelIndexOffset + ktx2::kLevelIndexEntrySize * level_count;
    const u64 kvd_offset = dfd_offset + dfd.size();
    u64 cursor = kvd_offset + kvd->size();
    // Levels are stored smallest first; each starts on the format's alignment.
    std::vector<ktx2::LevelIndex> index(level_count);
    for (u32 level = level_count; level-- > 0;) {
        const u64 alignment = ktx2::levelAlignment(*info);
        cursor = (cursor + alignment - 1) / alignment * alignment;
        index[level] = {cursor, texture.levels[level].size(), texture.levels[level].size()};
        cursor += texture.levels[level].size();
    }

    const ktx2::Header header{
        .vk_format = info->vk_format,
        .type_size = 1,
        .pixel_width = texture.width,
        .pixel_height = texture.height,
        .level_count = level_count,
        .dfd_byte_offset = static_cast<u32>(dfd_offset),
        .dfd_byte_length = static_cast<u32>(dfd.size()),
        .kvd_byte_offset = kvd->empty() ? 0 : static_cast<u32>(kvd_offset),
        .kvd_byte_length = static_cast<u32>(kvd->size()),
    };

    std::vector<u8> out;
    out.reserve(cursor);
    out.insert(out.end(), ktx2::kIdentifier.begin(), ktx2::kIdentifier.end());
    for (const u32 field : {header.vk_format, header.type_size, header.pixel_width, header.pixel_height, header.pixel_depth, header.layer_count, header.face_count, header.level_count, static_cast<u32>(header.supercompression), header.dfd_byte_offset, header.dfd_byte_length, header.kvd_byte_offset, header.kvd_byte_length}) {
        put32(out, field);
    }
    put64(out, header.sgd_byte_offset);
    put64(out, header.sgd_byte_length);
    for (const ktx2::LevelIndex& entry : index) {
        put64(out, entry.byte_offset);
        put64(out, entry.byte_length);
        put64(out, entry.uncompressed_byte_length);
    }
    out.insert(out.end(), dfd.begin(), dfd.end());
    out.insert(out.end(), kvd->begin(), kvd->end());
    for (u32 level = level_count; level-- > 0;) {
        out.resize(index[level].byte_offset, 0); // mip padding
        out.insert(out.end(), texture.levels[level].begin(), texture.levels[level].end());
    }
    return out;
}

std::expected<void, std::string> writeKtx2(const Ktx2Texture& texture, const std::filesystem::path& path) {
    const auto bytes = encodeKtx2(texture);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
        return std::unexpected("can't create " + path.parent_path().string() + ": " + error.message());
    }
    std::filesystem::path temporary = path;
    temporary += ".tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
        if (!file) {
            return std::unexpected("can't write " + temporary.string());
        }
    }
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return std::unexpected("can't rename into " + path.string());
    }
    return {};
}

} // namespace cooker::cook
