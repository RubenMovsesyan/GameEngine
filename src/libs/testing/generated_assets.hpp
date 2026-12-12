#pragma once
// Asset files generated on the fly, for tests that need many distinct models or images without
// checking any into the repo: the sandboxes (asset_stress, render_test) and cooker_test.
// Deterministic: the same id always writes the same bytes.

#include <common.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace testing {

inline constexpr u32 kGrid = 48; // quads per side of each generated mesh

// An uncompressed 32-bit TGA of size x size: 16-texel blocks, colours from `seed`.
inline void writeTga(const std::filesystem::path& path, u32 size, u32 seed) {
    std::vector<u8> bytes(18 + usize{size} * size * 4);
    bytes[2] = 2; // uncompressed true-colour
    bytes[12] = bytes[14] = static_cast<u8>(size & 0xff);
    bytes[13] = bytes[15] = static_cast<u8>(size >> 8);
    bytes[16] = 32;
    for (usize i = 0; i < usize{size} * size; i++) {
        const u32 x = static_cast<u32>(i % size) / 16;
        const u32 y = static_cast<u32>(i / size) / 16;
        u8* texel = bytes.data() + 18 + i * 4;
        texel[0] = static_cast<u8>((x * 37 + seed * 91) & 0xff);
        texel[1] = static_cast<u8>((y * 53 + seed * 17) & 0xff);
        texel[2] = static_cast<u8>(((x ^ y) * 29 + seed) & 0xff);
        texel[3] = 255;
    }
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// A wavy sheet: unique vertices per model, one external texture.
inline void writeModel(const std::filesystem::path& dir, u32 id) {
    const u32 side = kGrid + 1;
    std::vector<f32> vertices; // position, normal, uv
    for (u32 y = 0; y < side; y++) {
        for (u32 x = 0; x < side; x++) {
            const f32 u = static_cast<f32>(x) / kGrid;
            const f32 v = static_cast<f32>(y) / kGrid;
            const f32 h = 0.15f * std::sin(u * 9.0f + static_cast<f32>(id)) * std::cos(v * 7.0f);
            vertices.insert(vertices.end(), {u - 0.5f, h, v - 0.5f, 0.0f, 1.0f, 0.0f, u, v});
        }
    }
    std::vector<u32> indices;
    for (u32 y = 0; y < kGrid; y++) {
        for (u32 x = 0; x < kGrid; x++) {
            const u32 a = y * side + x;
            indices.insert(indices.end(), {a, a + side, a + 1, a + 1, a + side, a + side + 1});
        }
    }
    const std::string name = "m" + std::to_string(id);
    const usize vertex_bytes = vertices.size() * 4;
    const usize index_bytes = indices.size() * 4;
    std::ofstream bin(dir / (name + ".bin"), std::ios::binary);
    bin.write(reinterpret_cast<const char*>(vertices.data()), static_cast<std::streamsize>(vertex_bytes));
    bin.write(reinterpret_cast<const char*>(indices.data()), static_cast<std::streamsize>(index_bytes));

    const std::string count = std::to_string(vertices.size() / 8);
    std::ofstream(dir / (name + ".gltf"))
        << R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
        << R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}],)"
        << R"("materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicFactor":0}}],)"
        << R"("textures":[{"source":0}],"images":[{"uri":"t)" << id << R"(.tga"}],)"
        << R"("accessors":[{"bufferView":0,"componentType":5126,"count":)" << count << R"(,"type":"VEC3","min":[-0.5,-0.2,-0.5],"max":[0.5,0.2,0.5]},)"
        << R"({"bufferView":0,"byteOffset":12,"componentType":5126,"count":)" << count << R"(,"type":"VEC3"},)"
        << R"({"bufferView":0,"byteOffset":24,"componentType":5126,"count":)" << count << R"(,"type":"VEC2"},)"
        << R"({"bufferView":1,"componentType":5125,"count":)" << indices.size() << R"(,"type":"SCALAR"}],)"
        << R"("bufferViews":[{"buffer":0,"byteLength":)" << vertex_bytes << R"(,"byteStride":32},{"buffer":0,"byteOffset":)" << vertex_bytes
        << R"(,"byteLength":)" << index_bytes << R"(}],"buffers":[{"byteLength":)" << vertex_bytes + index_bytes << R"(,"uri":")" << name << R"(.bin"}]})";
}

} // namespace testing
