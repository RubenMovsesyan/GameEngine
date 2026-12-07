#pragma once

#include <engine/gpu/handle.hpp>

#include <common.h>

#include <sokol_gfx.h>

#include <atomic>
#include <memory>

struct VmaAllocator_T;

namespace gpu {

// GPU memory for immutable buffers and images (meshes, textures), sub-allocated from large
// blocks with VMA instead of one vkAllocateMemory per resource. Measured on the RTX 4080 SUPER
// (roadmap/async-gpu-upload.md): a dedicated allocation costs 55-250 us to make and ~22 us per
// object to free, which was 75% of the upload time for many small assets.
//
// The resource itself is still a sokol one: the VkImage/VkBuffer is created here and injected
// (sg_image_desc.vk_image / sg_buffer_desc.vk_buffer, our sokol branch); sokol uploads the
// data as it always has. Its memory is released through sokol's deferred-destruction queue
// (sg_vk_defer_release), so it is freed only once the GPU is done with it.
//
// It can also prepare a resource on any thread (gpu::prepareBuffer/prepareImage): create it and
// write its contents with the CPU -- images by host image copy (VK_EXT_host_image_copy), buffers
// by memcpy into device-local, host-visible memory (resizable BAR) -- so the frame thread only
// wraps it (gpu::tryMake*(Prepared&&)): no staging copy, no command, no new block on that thread.
//
// app::Context owns one: made right after sg_setup(), destroyed right after sg_shutdown() (which
// runs the last deferred releases). While it exists, gpu::tryMakeBuffer/tryMakeImage send every
// resource handles() accepts here; everything else, and anything that fails here, goes to
// sokol as before. Vulkan only. prepare*() and discard() on any thread; the rest on the frame
// thread, like the rest of sokol.
class ResourceAllocator {
    public:
        struct Options {
                bool prepare = true;          // allow prepare*() at all
                bool host_image_copy = false; // VK_EXT_host_image_copy is enabled on sokol's device
        };
        explicit ResourceAllocator(Options options); // sokol must be set up
        ~ResourceAllocator();
        ResourceAllocator(const ResourceAllocator&) = delete;
        ResourceAllocator& operator=(const ResourceAllocator&) = delete;

        // Immutable, with data, not storage / external memory / already injected.
        static bool handles(const sg_buffer_desc& desc);
        // Immutable, with data, single-sampled, not an attachment / storage / already injected.
        static bool handles(const sg_image_desc& desc);

        // nullptr if VMA or sokol refused it; the caller then falls back to sokol.
        BufferHandle tryMakeBuffer(const sg_buffer_desc& desc);
        ImageHandle tryMakeImage(const sg_image_desc& desc);

        // Any thread. Empty if this resource or this device can't (see gpu::prepare*).
        PreparedBuffer prepareBuffer(const sg_buffer_desc& desc);
        PreparedImage prepareImage(const sg_image_desc& desc);
        // Frame thread.
        BufferHandle wrap(PreparedBuffer&& prepared);
        ImageHandle wrap(PreparedImage&& prepared);
        bool prepares() const; // prepare*() is allowed (VMA up, GAMEENGINE_WORKER_UPLOADS on)
        // Any thread: frees prepared memory sokol never saw.
        static void discard(void* memory);

        struct Stats {
                u64 allocations = 0;     // live resources made here
                u64 blocks = 0;          // vkAllocateMemory blocks VMA holds for them
                u64 allocated_bytes = 0; // in use by resources
                u64 block_bytes = 0;     // reserved in blocks
        };
        Stats stats() const;

        // The allocator gpu::tryMake* uses, or nullptr (none made, or GAMEENGINE_VMA=0).
        static ResourceAllocator* active();

    private:
        struct Native; // Vulkan device, host image copy entry points and per-format answers
        std::unique_ptr<Native> m_native;
        VmaAllocator_T* m_vma = nullptr;
        std::atomic<u64> m_live{0}; // resources not yet released; must be 0 at destruction
};

} // namespace gpu
