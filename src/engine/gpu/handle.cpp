#include <engine/gpu/handle.hpp>

#if !defined(GAMEENGINE_METAL)
#include <engine/gpu/resource_allocator.hpp>
#endif

#include <rlog.h>

namespace gpu {

namespace {

// One shared_ptr factory per resource kind: allocate the id, hand back a handle whose deleter
// destroys it. An exhausted pool gives an invalid id; anything else that failed, a FAILED state.
template <typename Handle, typename Id, typename Desc, Id (*Make)(const Desc*), sg_resource_state (*Query)(Id), void (*Destroy)(Id)>
Handle tryMakeResource(const Desc& desc, const char* kind) {
    const Id id = Make(&desc);
    if (id.id == SG_INVALID_ID || Query(id) == SG_RESOURCESTATE_FAILED) {
        RLOG(LL_ERROR, "gpu: could not create %s \"%s\"", kind, desc.label != nullptr ? desc.label : "");
        if (id.id != SG_INVALID_ID) {
            Destroy(id);
        }
        return nullptr;
    }
    return Handle(new Id(id), [](const Id* owned) {
        Destroy(*owned);
        delete owned;
    });
}

template <typename Handle>
Handle orFatal(Handle handle, const char* kind) {
    if (handle == nullptr) {
        RLOG(LL_FATAL, "gpu: %s creation failed; raise app::Context::Config::gpu if a pool is exhausted", kind);
    }
    return handle;
}

} // namespace

BufferHandle tryMakeBuffer(const sg_buffer_desc& desc) {
#if !defined(GAMEENGINE_METAL)
    // Immutable meshes and the like: sub-allocated memory (see ResourceAllocator).
    if (ResourceAllocator* allocator = ResourceAllocator::active(); allocator != nullptr && ResourceAllocator::handles(desc)) {
        if (BufferHandle buffer = allocator->tryMakeBuffer(desc)) {
            return buffer;
        }
    }
#endif
    return tryMakeResource<BufferHandle, sg_buffer, sg_buffer_desc, sg_make_buffer, sg_query_buffer_state, sg_destroy_buffer>(desc, "buffer");
}

ImageHandle tryMakeImage(const sg_image_desc& desc) {
#if !defined(GAMEENGINE_METAL)
    // Textures: sub-allocated memory (see ResourceAllocator).
    if (ResourceAllocator* allocator = ResourceAllocator::active(); allocator != nullptr && ResourceAllocator::handles(desc)) {
        if (ImageHandle image = allocator->tryMakeImage(desc)) {
            return image;
        }
    }
#endif
    return tryMakeResource<ImageHandle, sg_image, sg_image_desc, sg_make_image, sg_query_image_state, sg_destroy_image>(desc, "image");
}

PreparedBuffer prepareBuffer([[maybe_unused]] const sg_buffer_desc& desc) {
#if !defined(GAMEENGINE_METAL)
    if (ResourceAllocator* allocator = ResourceAllocator::active(); allocator != nullptr) {
        return allocator->prepareBuffer(desc);
    }
#endif
    return {};
}

PreparedImage prepareImage([[maybe_unused]] const sg_image_desc& desc) {
#if !defined(GAMEENGINE_METAL)
    if (ResourceAllocator* allocator = ResourceAllocator::active(); allocator != nullptr) {
        return allocator->prepareImage(desc);
    }
#endif
    return {};
}

BufferHandle tryMakeBuffer([[maybe_unused]] PreparedBuffer&& prepared) {
#if !defined(GAMEENGINE_METAL)
    if (ResourceAllocator* allocator = ResourceAllocator::active(); allocator != nullptr && prepared) {
        return allocator->wrap(std::move(prepared));
    }
#endif
    RLOG(LL_ERROR, "gpu: no prepared buffer to wrap");
    return nullptr;
}

ImageHandle tryMakeImage([[maybe_unused]] PreparedImage&& prepared) {
#if !defined(GAMEENGINE_METAL)
    if (ResourceAllocator* allocator = ResourceAllocator::active(); allocator != nullptr && prepared) {
        return allocator->wrap(std::move(prepared));
    }
#endif
    RLOG(LL_ERROR, "gpu: no prepared image to wrap");
    return nullptr;
}

bool workerUploads() {
#if !defined(GAMEENGINE_METAL)
    const ResourceAllocator* allocator = ResourceAllocator::active();
    return allocator != nullptr && allocator->prepares();
#else
    return false;
#endif
}

namespace detail {
void discardPrepared([[maybe_unused]] void* memory) {
#if !defined(GAMEENGINE_METAL)
    ResourceAllocator::discard(memory);
#endif
}
} // namespace detail

ViewHandle tryMakeView(const sg_view_desc& desc) {
    return tryMakeResource<ViewHandle, sg_view, sg_view_desc, sg_make_view, sg_query_view_state, sg_destroy_view>(desc, "view");
}

BufferHandle makeBuffer(const sg_buffer_desc& desc) {
    return orFatal(tryMakeBuffer(desc), "buffer");
}

ImageHandle makeImage(const sg_image_desc& desc) {
    return orFatal(tryMakeImage(desc), "image");
}

SamplerHandle makeSampler(const sg_sampler_desc& desc) {
    return orFatal(
        tryMakeResource<SamplerHandle, sg_sampler, sg_sampler_desc, sg_make_sampler, sg_query_sampler_state, sg_destroy_sampler>(desc, "sampler"), "sampler"
    );
}

ViewHandle makeView(const sg_view_desc& desc) {
    return orFatal(tryMakeView(desc), "view");
}

std::optional<NativeHandle> nativeHandle(sg_buffer buffer) {
    switch (sg_query_backend()) {
        case SG_BACKEND_GLCORE:
        case SG_BACKEND_GLES3: {
            const sg_gl_buffer_info info = sg_gl_query_buffer_info(buffer);
            return NativeHandle{.gl_name = info.buf[info.active_slot]};
        }
        case SG_BACKEND_D3D11:
            return NativeHandle{.object = sg_d3d11_query_buffer_info(buffer).buf};
        case SG_BACKEND_METAL_IOS:
        case SG_BACKEND_METAL_MACOS:
        case SG_BACKEND_METAL_SIMULATOR: {
            const sg_mtl_buffer_info info = sg_mtl_query_buffer_info(buffer);
            return NativeHandle{.object = info.buf[info.active_slot]};
        }
        case SG_BACKEND_WGPU:
            return NativeHandle{.object = sg_wgpu_query_buffer_info(buffer).buf};
        case SG_BACKEND_VULKAN: {
            const sg_vk_buffer_info info = sg_vk_query_buffer_info(buffer);
            return NativeHandle{
                .vk_buffer = info.buffer, .vk_memory = info.memory, .vk_memory_size = info.memory_size};
        }
        case SG_BACKEND_DUMMY:
            return std::nullopt;
    }
    return std::nullopt;
}

std::optional<NativeHandle> nativeHandle(sg_image image) {
    switch (sg_query_backend()) {
        case SG_BACKEND_GLCORE:
        case SG_BACKEND_GLES3: {
            const sg_gl_image_info info = sg_gl_query_image_info(image);
            return NativeHandle{.gl_name = info.tex[info.active_slot]};
        }
        case SG_BACKEND_D3D11:
            return NativeHandle{.object = sg_d3d11_query_image_info(image).res};
        case SG_BACKEND_METAL_IOS:
        case SG_BACKEND_METAL_MACOS:
        case SG_BACKEND_METAL_SIMULATOR: {
            const sg_mtl_image_info info = sg_mtl_query_image_info(image);
            return NativeHandle{.object = info.tex[info.active_slot]};
        }
        case SG_BACKEND_WGPU:
            return NativeHandle{.object = sg_wgpu_query_image_info(image).tex};
        case SG_BACKEND_VULKAN:
            // Image interop isn't wired yet -- only buffers need it (CUDA point sim).
            return std::nullopt;
        case SG_BACKEND_DUMMY:
            return std::nullopt;
    }
    return std::nullopt;
}

} // namespace gpu
