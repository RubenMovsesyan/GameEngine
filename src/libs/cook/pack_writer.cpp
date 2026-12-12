#include <libs/cook/pack_writer.hpp>

#include <engine/assets/pack.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <unistd.h>

namespace cook {

namespace {

namespace pack = assets::pack;

template <typename T>
void put(std::vector<u8>& out, T value) {
    const auto* bytes = reinterpret_cast<const u8*>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(T));
}

} // namespace

std::expected<PackWritten, std::string> writePack(const std::filesystem::path& output, std::vector<PackInput> inputs) {
    std::ranges::sort(inputs, {}, &PackInput::name);
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (inputs[i].name.empty()) {
            return std::unexpected("pack: an entry has no name (" + inputs[i].file.string() + ")");
        }
        if (i > 0 && inputs[i].name == inputs[i - 1].name) {
            return std::unexpected("pack: two entries are called `" + inputs[i].name + "` (" + inputs[i - 1].file.string() + ", " + inputs[i].file.string() + ")");
        }
    }
    std::error_code error;
    std::filesystem::create_directories(output.parent_path(), error);
    const std::filesystem::path temporary = output.string() + ".tmp" + std::to_string(::getpid());
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    if (!out) {
        return std::unexpected("pack: can't write " + temporary.string());
    }
    const auto fail = [&](std::string message) {
        out.close();
        std::filesystem::remove(temporary, error);
        return std::unexpected(std::move(message));
    };

    std::array<u8, pack::kHeaderSize> header{};
    out.write(reinterpret_cast<const char*>(header.data()), header.size()); // filled in last
    u64 at = pack::kHeaderSize;
    std::vector<u8> index;
    std::vector<char> buffer(std::size_t{1} << 20);
    for (const PackInput& input : inputs) {
        const u64 padding = (pack::kAlignment - at % pack::kAlignment) % pack::kAlignment;
        static constexpr std::array<char, pack::kAlignment> kZeros{};
        out.write(kZeros.data(), static_cast<std::streamsize>(padding));
        at += padding;
        std::ifstream in(input.file, std::ios::binary);
        if (!in) {
            return fail("pack: can't open " + input.file.string() + " (`" + input.name + "`)");
        }
        u64 size = 0;
        while (in) {
            in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const auto got = in.gcount();
            out.write(buffer.data(), got);
            size += static_cast<u64>(got);
        }
        if (in.bad()) {
            return fail("pack: can't read " + input.file.string());
        }
        put(index, at);
        put(index, size);
        put(index, static_cast<u32>(input.name.size()));
        index.insert(index.end(), input.name.begin(), input.name.end());
        at += size;
    }
    const u64 index_offset = at;
    out.write(reinterpret_cast<const char*>(index.data()), static_cast<std::streamsize>(index.size()));

    std::memcpy(header.data(), pack::kMagic.data(), pack::kMagic.size());
    const u32 version = pack::kVersion;
    const u32 count = static_cast<u32>(inputs.size());
    const u64 index_size = index.size();
    std::memcpy(header.data() + 8, &version, 4);
    std::memcpy(header.data() + 12, &count, 4);
    std::memcpy(header.data() + 16, &index_offset, 8);
    std::memcpy(header.data() + 24, &index_size, 8);
    out.seekp(0);
    out.write(reinterpret_cast<const char*>(header.data()), header.size());
    out.close();
    if (!out) {
        return fail("pack: can't write " + temporary.string());
    }
    std::filesystem::rename(temporary, output, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return std::unexpected("pack: can't rename to " + output.string());
    }
    return PackWritten{inputs.size(), index_offset + index_size};
}

} // namespace cook
