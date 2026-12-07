#pragma once

#include <common.h>

#include <sokol_gfx.h>

#include <memory>
#include <optional>
#include <utility>

namespace gpu {

// sokol resources are plain 32-bit ids with no refcount of their own, but meshes share
// vertex/index buffers, so ownership is shared and the last holder destroys the resource.
using BufferHandle = std::shared_ptr<const sg_buffer>;
using ImageHandle = std::shared_ptr<const sg_image>;
using SamplerHandle = std::shared_ptr<const sg_sampler>;
using ViewHandle = std::shared_ptr<const sg_view>;

// All of these must be called on the thread that owns the sokol_gfx context. make*: failure
// is fatal (renderer setup). tryMake*: failure is logged and returns null (game assets).
BufferHandle makeBuffer(const sg_buffer_desc&);
ImageHandle makeImage(const sg_image_desc&);
SamplerHandle makeSampler(const sg_sampler_desc&);
ViewHandle makeView(const sg_view_desc&);

BufferHandle tryMakeBuffer(const sg_buffer_desc&);
ImageHandle tryMakeImage(const sg_image_desc&);
ViewHandle tryMakeView(const sg_view_desc&);

namespace detail {
void discardPrepared(void* memory); // never used by the GPU, so freed at once, on any thread
}

// A buffer or image whose GPU memory was created and filled off the frame thread (Vulkan: VMA
// memory written by the CPU; see ResourceAllocator), waiting for tryMake*() on the frame thread
// to hand it to sokol, which then costs microseconds. Dropping one unused frees it.
template <typename Desc>
class Prepared {
    public:
        Prepared() = default;
        Prepared(Prepared&& other) noexcept : m_memory(std::exchange(other.m_memory, nullptr)), m_desc(other.m_desc) {}
        Prepared& operator=(Prepared&& other) noexcept {
            if (this != &other) {
                reset();
                m_memory = std::exchange(other.m_memory, nullptr);
                m_desc = other.m_desc;
            }
            return *this;
        }
        Prepared(const Prepared&) = delete;
        Prepared& operator=(const Prepared&) = delete;
        ~Prepared() { reset(); }

        explicit operator bool() const { return m_memory != nullptr; }
        void reset() {
            if (m_memory != nullptr) {
                detail::discardPrepared(std::exchange(m_memory, nullptr));
            }
        }

    private:
        friend class ResourceAllocator;
        void* m_memory = nullptr;
        Desc m_desc = {}; // without data
};
using PreparedBuffer = Prepared<sg_buffer_desc>;
using PreparedImage = Prepared<sg_image_desc>;

// Any thread, and they touch no sokol state, so a JobPool worker can call them right after
// decoding. Empty when this resource can't be prepared here (Metal, GAMEENGINE_VMA=0, no host
// image copy for the format, no resizable-BAR memory left, ...): then pass the desc, with its
// data, to tryMake*() on the frame thread as before. desc.label must outlive the result.
PreparedBuffer prepareBuffer(const sg_buffer_desc&);
PreparedImage prepareImage(const sg_image_desc&);

// Whether prepare*() can succeed at all here (Vulkan, VMA and GAMEENGINE_WORKER_UPLOADS on).
// Any thread.
bool workerUploads();

// Frame thread. Wraps the prepared memory in a sokol resource; null (and logged) on failure.
BufferHandle tryMakeBuffer(PreparedBuffer&&);
ImageHandle tryMakeImage(PreparedImage&&);

// A resource's backend-native GPU handle, for handing it to CUDA / Metal / SYCL.
struct NativeHandle {
        const void* object = nullptr; // ID3D11Buffer* / id<MTLBuffer> / WGPUBuffer / ...
        u32 gl_name = 0;              // GL object name; only set on the GL backends
        // Vulkan: raw handles as u64 (VkBuffer/VkDeviceMemory are non-dispatchable). Only
        // vk_buffer is set for images. vk_memory_size is the allocation size, >= the
        // resource size. Reachable only because of the gameengine/vk-interop sokol fork
        // (sg_vk_query_buffer_info); see roadmap/compute-ray-tracer.md.
        u64 vk_buffer = 0;
        u64 vk_memory = 0;
        u64 vk_memory_size = 0;
};

// Backend-native GPU handle for a resource, or std::nullopt on SG_BACKEND_DUMMY. On Vulkan
// this depends on the forked sokol's sg_vk_query_* accessors.
std::optional<NativeHandle> nativeHandle(sg_buffer);
std::optional<NativeHandle> nativeHandle(sg_image);

} // namespace gpu
