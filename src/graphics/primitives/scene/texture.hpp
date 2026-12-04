#pragma once

#include <gpu/handle.hpp>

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

    usize byteSize() const { return bytes.size(); }
};

// A GPU-resident 2D texture. Copies share the same image.
class Texture {
    public:
        // Failure is fatal in create(), nullopt in tryCreate().
        static Texture create(std::span<const u8> pixels, u32 width, u32 height, sg_pixel_format format = SG_PIXELFORMAT_RGBA8);
        static std::optional<Texture> tryCreate(const PixelData& pixels);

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

        gpu::ImageHandle m_image;
        gpu::ViewHandle m_view;
        u32 m_width = 0;
        u32 m_height = 0;
        u32 m_mip_levels = 1;
        usize m_byte_size = 0;
};

} // namespace graphics::primitives::scene
