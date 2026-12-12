#include <engine/assets/cooked.hpp>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <system_error>

namespace assets::cooked {

u64 fnv1a64(std::span<const u8> bytes) {
    u64 hash = 0xcbf29ce484222325ull;
    for (const u8 byte : bytes) {
        hash = (hash ^ byte) * 0x100000001b3ull;
    }
    return hash;
}

std::string hex64(u64 value) {
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(value));
    return text;
}

std::vector<std::pair<std::string, std::string>> sourceMetadata(const std::filesystem::path& source, std::span<const u8> bytes, std::filesystem::file_time_type modified) {
    return {
        {std::string(kSource), source.generic_string()},
        {std::string(kSourceSize), std::to_string(bytes.size())},
        {std::string(kSourceMtime), std::to_string(modified.time_since_epoch().count())},
        {std::string(kSourceHash), hex64(fnv1a64(bytes))},
    };
}

SourceCheck checkSource(std::span<const std::pair<std::string, std::string>> metadata, const std::filesystem::path& source) {
    std::error_code error;
    const bool exists = std::filesystem::is_regular_file(source, error);
    if (!exists) {
        return {Freshness::NoSource, {}};
    }
    const auto size = ktx2::findValue(metadata, kSourceSize);
    const auto mtime = ktx2::findValue(metadata, kSourceMtime);
    const auto hash = ktx2::findValue(metadata, kSourceHash);
    if (!size || !mtime || !hash) {
        return {Freshness::Stale, "it doesn't record what it was cooked from"};
    }
    const auto actual_size = std::filesystem::file_size(source, error);
    if (error) {
        return {Freshness::Stale, "can't stat the source: " + error.message()};
    }
    if (std::to_string(actual_size) != *size) {
        return {Freshness::Stale, "the source is " + std::to_string(actual_size) + " bytes, it was " + std::string(*size)};
    }
    const auto modified = std::filesystem::last_write_time(source, error);
    if (!error && std::to_string(modified.time_since_epoch().count()) == *mtime) {
        return {Freshness::Fresh, {}};
    }
    // Same size, another time: a checkout or a copy, or an edit that kept the size. The bytes say.
    std::ifstream file(source, std::ios::binary);
    const std::vector<u8> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    if (!file.bad() && hex64(fnv1a64(bytes)) == *hash) {
        return {Freshness::Fresh, {}};
    }
    return {Freshness::Stale, "the source changed since it was cooked"};
}

} // namespace assets::cooked
