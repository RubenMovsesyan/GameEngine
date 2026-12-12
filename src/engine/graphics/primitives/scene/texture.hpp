#pragma once

#include <engine/gpu/handle.hpp>

#include <array>
#include <optional>
#include <span>
#include <vector>

namespace graphics::primitives::scene {

// CPU-side pixels, ready to upload. Any sokol format, block-compressed ones included; mip
// levels back to back in `bytes`, largest first. Built on any thread.
struct PixelData {
    struct Level {
        usize offset = 0;
        usize size = 0;
    };

    sg_pixel_format format = SG_PIXELFORMAT_RGBA8;
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> bytes;
    std::vector<Level> levels;
    // Set by prepareUpload(): the GPU image already holds the pixels, and `bytes` is freed.
    gpu::PreparedImage prepared;
    usize prepared_bytes = 0;

    usize byteSize() const { return bytes.size(); } // CPU memory still waiting to upload
    // What the GPU image will hold: the levels alone. Less than bytes.size() when `bytes` is a
    // whole cooked file, header and metadata included.
    usize levelBytes() const {
        usize total = 0;
        for (const Level& level : levels) {
            total += level.size;
        }
        return total;
    }
};

// Any thread (a decode worker): creates the GPU image and writes the pixels into it now, so
// Texture::tryCreate() on the frame thread only wraps it. Leaves `pixels` as it was when the
// device can't (see gpu::prepareImage); tryCreate() then uploads it the usual way.
void prepareUpload(PixelData& pixels);

// A GPU-resident 2D texture. Copies share the same image.
class Texture {
    public:
        // Failure is fatal in create(), nullopt in tryCreate().
        static Texture create(std::span<const u8> pixels, u32 width, u32 height, sg_pixel_format format = SG_PIXELFORMAT_RGBA8);
        static std::optional<Texture> tryCreate(PixelData&& pixels);

        static Texture solid(std::array<u8, 4> rgba); // 1x1
        static Texture checkerboard();                // 2x2 fuchsia/black: "this failed to load"

        sg_image image() const { return m_image ? *m_image : sg_image{}; }
        // Texture view, bound straight into sg_bindings.views[].
        sg_view view() const { return m_view ? *m_view : sg_view{}; }
        u32 width() const { return m_width; }
        u32 height() const { return m_height; }
        u32 mipLevels() const { return m_mip_levels; }
        usize byteSize() const { return m_byte_size; } // GPU memory

    private:
        Texture() = default;
        static std::optional<Texture> withView(gpu::ImageHandle image); // adds the texture view

        gpu::ImageHandle m_image;
        gpu::ViewHandle m_view;
        u32 m_width = 0;
        u32 m_height = 0;
        u32 m_mip_levels = 1;
        usize m_byte_size = 0;
};

} // namespace graphics::primitives::scene
