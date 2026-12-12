#include <engine/assets/pack.hpp>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace assets::pack {

namespace {

template <typename T>
T readAt(std::span<const u8> bytes, u64 at) {
    T value{};
    std::memcpy(&value, bytes.data() + at, sizeof(T));
    return value;
}

bool inBounds(u64 offset, u64 length, u64 size) {
    return offset <= size && length <= size - offset;
}

std::string text(u64 value) {
    return std::to_string(value);
}

// Reads exactly bytes.size() bytes at offset; false on a short read or an error.
bool preadAll(int fd, std::span<u8> bytes, u64 offset) {
    usize done = 0;
    while (done < bytes.size()) {
        const ssize_t got = ::pread(fd, bytes.data() + done, bytes.size() - done, static_cast<off_t>(offset + done));
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            return false;
        }
        done += static_cast<usize>(got);
    }
    return true;
}

} // namespace

std::expected<std::pair<u64, u64>, std::string> indexRange(std::span<const u8> header, u64 file_size) {
    if (header.size() < kHeaderSize || file_size < kHeaderSize) {
        return std::unexpected("pack: " + text(file_size) + " bytes is shorter than a header");
    }
    if (std::memcmp(header.data(), kMagic.data(), kMagic.size()) != 0) {
        return std::unexpected("pack: not a pack file (bad magic)");
    }
    if (const u32 version = readAt<u32>(header, 8); version != kVersion) {
        return std::unexpected("pack: version " + text(version) + "; this engine reads version " + text(kVersion));
    }
    const u64 offset = readAt<u64>(header, 16);
    const u64 size = readAt<u64>(header, 24);
    if (!inBounds(offset, size, file_size) || offset < kHeaderSize) {
        return std::unexpected("pack: the index (" + text(size) + " bytes at " + text(offset) + ") is out of bounds");
    }
    return std::pair{offset, size};
}

std::expected<std::vector<Entry>, std::string> parseIndex(std::span<const u8> header, std::span<const u8> index, u64 file_size) {
    const auto range = indexRange(header, file_size);
    if (!range) {
        return std::unexpected(range.error());
    }
    if (index.size() != range->second) {
        return std::unexpected("pack: the index is " + text(index.size()) + " bytes, the header says " + text(range->second));
    }
    const u32 count = readAt<u32>(header, 12);
    std::vector<Entry> entries;
    entries.reserve(std::min<u64>(count, index.size() / 20));
    u64 at = 0;
    for (u32 i = 0; i < count; ++i) {
        if (index.size() - at < 20) {
            return std::unexpected("pack: the index ends inside entry " + text(i));
        }
        Entry entry{.name = {}, .offset = readAt<u64>(index, at), .size = readAt<u64>(index, at + 8)};
        const u32 length = readAt<u32>(index, at + 16);
        at += 20;
        if (length == 0 || length > index.size() - at) {
            return std::unexpected("pack: entry " + text(i) + "'s name (" + text(length) + " bytes) is empty or out of bounds");
        }
        entry.name.assign(reinterpret_cast<const char*>(index.data() + at), length);
        at += length;
        if (!entries.empty() && !(entries.back().name < entry.name)) {
            return std::unexpected("pack: entry `" + entry.name + "` is out of order or a duplicate");
        }
        // The data area: after the header, before the index.
        if (entry.offset < kHeaderSize || entry.offset % kAlignment != 0 || !inBounds(entry.offset, entry.size, range->first)) {
            return std::unexpected("pack: entry `" + entry.name + "` (" + text(entry.size) + " bytes at " + text(entry.offset) + ") is out of bounds or misaligned");
        }
        entries.push_back(std::move(entry));
    }
    if (at != index.size()) {
        return std::unexpected("pack: " + text(index.size() - at) + " bytes after the last index entry");
    }
    return entries;
}

std::expected<Pack, std::string> Pack::open(const std::filesystem::path& file) {
    Pack pack;
    pack.m_file = file;
    pack.m_fd = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
    if (pack.m_fd < 0) {
        return std::unexpected("pack: can't open " + file.string() + ": " + std::strerror(errno));
    }
    std::error_code error;
    const u64 size = std::filesystem::file_size(file, error);
    if (error) {
        return std::unexpected("pack: can't stat " + file.string() + ": " + error.message());
    }
    std::array<u8, kHeaderSize> header{};
    if (size < kHeaderSize || !preadAll(pack.m_fd, header, 0)) {
        return std::unexpected(file.string() + ": pack: " + text(size) + " bytes is shorter than a header");
    }
    const auto range = indexRange(header, size);
    if (!range) {
        return std::unexpected(file.string() + ": " + range.error());
    }
    std::vector<u8> index(range->second);
    if (!preadAll(pack.m_fd, index, range->first)) {
        return std::unexpected(file.string() + ": pack: can't read the index");
    }
    auto entries = parseIndex(header, index, size);
    if (!entries) {
        return std::unexpected(file.string() + ": " + entries.error());
    }
    pack.m_entries = std::move(*entries);
    return pack;
}

Pack::Pack(Pack&& other) noexcept : m_file(std::move(other.m_file)), m_fd(other.m_fd), m_entries(std::move(other.m_entries)) {
    other.m_fd = -1;
}

Pack& Pack::operator=(Pack&& other) noexcept {
    if (this != &other) {
        if (m_fd >= 0) {
            ::close(m_fd);
        }
        m_file = std::move(other.m_file);
        m_fd = other.m_fd;
        m_entries = std::move(other.m_entries);
        other.m_fd = -1;
    }
    return *this;
}

Pack::~Pack() {
    if (m_fd >= 0) {
        ::close(m_fd);
    }
}

const Entry* Pack::find(std::string_view name) const {
    const auto it = std::ranges::lower_bound(m_entries, name, {}, [](const Entry& entry) { return std::string_view(entry.name); });
    return it != m_entries.end() && it->name == name ? &*it : nullptr;
}

std::expected<std::vector<u8>, std::string> Pack::read(const Entry& entry) const {
    std::vector<u8> bytes(entry.size);
    if (!preadAll(m_fd, bytes, entry.offset)) {
        return std::unexpected(m_file.string() + ": can't read `" + entry.name + "`");
    }
    return bytes;
}

std::expected<PackSet, std::string> PackSet::openDirectory(const std::filesystem::path& dir) {
    std::error_code error;
    if (!std::filesystem::is_directory(dir, error)) {
        return std::unexpected("pack: " + dir.string() + " is not a directory");
    }
    std::vector<std::filesystem::path> files;
    for (const auto& item : std::filesystem::directory_iterator(dir, error)) {
        if (item.path().extension() == ".pack" && item.is_regular_file(error)) {
            files.push_back(item.path());
        }
    }
    std::ranges::sort(files);
    PackSet set;
    set.m_directory = dir;
    for (const std::filesystem::path& file : files) {
        auto pack = Pack::open(file);
        if (!pack) {
            return std::unexpected(pack.error());
        }
        for (const Entry& entry : pack->entries()) {
            if (set.contains(entry.name)) {
                set.m_duplicates.push_back(entry.name);
            }
        }
        set.m_packs.push_back(std::move(*pack));
    }
    return set;
}

bool PackSet::contains(std::string_view name) const {
    return std::ranges::any_of(m_packs, [&](const Pack& pack) { return pack.find(name) != nullptr; });
}

std::expected<std::vector<u8>, std::string> PackSet::read(std::string_view name) const {
    for (const Pack& pack : m_packs) {
        if (const Entry* entry = pack.find(name)) {
            return pack.read(*entry);
        }
    }
    return std::unexpected("`" + std::string(name) + "` is in none of the packs in " + m_directory.string());
}

} // namespace assets::pack
