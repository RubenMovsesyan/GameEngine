#include <engine/gpu/resource_allocator.hpp>

#include <rlog.h>
#include <vulkan/vulkan.h>

#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 1
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#include <vk_mem_alloc.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace gpu {

namespace {

std::atomic<ResourceAllocator*> g_active = nullptr; // set for the allocator's lifetime; see active()

// What sg_vk_defer_release() frees once the GPU is past every frame that used the resource.
struct Release {
        VmaAllocator vma = nullptr;
        VkImage image = VK_NULL_HANDLE;
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation allocation = nullptr;
        std::atomic<u64>* live = nullptr;
};

void release(void* user) {
    Release* r = static_cast<Release*>(user);
    if (r->image != VK_NULL_HANDLE) {
        vmaDestroyImage(r->vma, r->image, r->allocation);
    } else {
        vmaDestroyBuffer(r->vma, r->buffer, r->allocation);
    }
    r->live->fetch_sub(1, std::memory_order_relaxed);
    delete r;
}

// The resource's sokol id and its VMA memory go together: sokol's slot now, the memory once
// the GPU is done with it.
template <typename Handle, typename Id, void (*Destroy)(Id)>
Handle own(Id id, Release* memory) {
    return Handle(new Id(id), [memory](const Id* owned) {
        Destroy(*owned);
        sg_vk_defer_release(release, memory);
        delete owned;
    });
}

const char* layoutName(VkImageLayout layout) {
    switch (layout) {
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
            return "SHADER_READ_ONLY_OPTIMAL";
        case VK_IMAGE_LAYOUT_GENERAL:
            return "GENERAL";
        default:
            return "?";
    }
}

} // namespace

struct ResourceAllocator::Native {
        VkPhysicalDevice physical_device = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        bool prepare = false;
        // Host image copy: the layout pixels are written in, then SHADER_READ_ONLY_OPTIMAL (what
        // sokol expects of a texture). UNDEFINED = images can't be prepared.
        VkImageLayout copy_layout = VK_IMAGE_LAYOUT_UNDEFINED;
        PFN_vkCopyMemoryToImageEXT copy_memory_to_image = nullptr;
        PFN_vkTransitionImageLayoutEXT transition_image_layout = nullptr;

        std::mutex mutex;
        std::unordered_map<VkFormat, bool> formats; // host-copyable without losing device speed

        // Host image copy must be a format feature, and must not cost the image its optimal
        // device layout (HOST_TRANSFER usage can turn compression off on some GPUs).
        bool hostCopyable(const VkImageCreateInfo& info) {
            std::lock_guard lock(mutex);
            if (const auto found = formats.find(info.format); found != formats.end()) {
                return found->second;
            }
            VkFormatProperties3 features = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
            VkFormatProperties2 properties = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &features};
            vkGetPhysicalDeviceFormatProperties2(physical_device, info.format, &properties);
            bool ok = (features.optimalTilingFeatures & VK_FORMAT_FEATURE_2_HOST_IMAGE_TRANSFER_BIT_EXT) != 0;
            if (ok) {
                VkHostImageCopyDevicePerformanceQueryEXT performance = {.sType = VK_STRUCTURE_TYPE_HOST_IMAGE_COPY_DEVICE_PERFORMANCE_QUERY_EXT};
                VkImageFormatProperties2 image_properties = {.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, .pNext = &performance};
                const VkPhysicalDeviceImageFormatInfo2 image_info = {
                    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
                    .format = info.format,
                    .type = info.imageType,
                    .tiling = info.tiling,
                    .usage = info.usage,
                    .flags = info.flags,
                };
                ok = vkGetPhysicalDeviceImageFormatProperties2(physical_device, &image_info, &image_properties) == VK_SUCCESS &&
                     performance.optimalDeviceAccess == VK_TRUE;
            }
            if (!ok) {
                RLOG(LL_INFO, "gpu: VkFormat %d is uploaded on the frame thread (no fast host image copy)", static_cast<int>(info.format));
            }
            formats.emplace(info.format, ok);
            return ok;
        }
};

ResourceAllocator::ResourceAllocator(Options options) : m_native(std::make_unique<Native>()) {
    const sg_vk_device_info device = sg_vk_query_device_info();
    m_native->physical_device = reinterpret_cast<VkPhysicalDevice>(device.physical_device);
    m_native->device = reinterpret_cast<VkDevice>(device.device);
    m_native->prepare = options.prepare;
    if (options.prepare && options.host_image_copy) {
        VkPhysicalDeviceHostImageCopyPropertiesEXT copy = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 properties = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &copy};
        vkGetPhysicalDeviceProperties2(m_native->physical_device, &properties);
        std::vector<VkImageLayout> dst(copy.copyDstLayoutCount);
        std::vector<VkImageLayout> src(copy.copySrcLayoutCount);
        copy.pCopyDstLayouts = dst.data();
        copy.pCopySrcLayouts = src.data();
        vkGetPhysicalDeviceProperties2(m_native->physical_device, &properties);
        const auto in = [](const std::vector<VkImageLayout>& list, VkImageLayout layout) { return std::ranges::find(list, layout) != list.end(); };
        // A host layout transition's layouts must both be in one of the two lists.
        const VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (in(dst, read)) {
            m_native->copy_layout = read;
        } else if (in(dst, VK_IMAGE_LAYOUT_GENERAL) && (in(src, read))) {
            m_native->copy_layout = VK_IMAGE_LAYOUT_GENERAL;
        }
        m_native->copy_memory_to_image =
            reinterpret_cast<PFN_vkCopyMemoryToImageEXT>(vkGetDeviceProcAddr(m_native->device, "vkCopyMemoryToImageEXT"));
        m_native->transition_image_layout =
            reinterpret_cast<PFN_vkTransitionImageLayoutEXT>(vkGetDeviceProcAddr(m_native->device, "vkTransitionImageLayoutEXT"));
        if (m_native->copy_memory_to_image == nullptr || m_native->transition_image_layout == nullptr) {
            m_native->copy_layout = VK_IMAGE_LAYOUT_UNDEFINED;
        }
    }
    if (options.prepare) {
        RLOG(LL_INFO, "gpu: worker uploads on: buffers by resizable BAR, images %s%s", m_native->copy_layout != VK_IMAGE_LAYOUT_UNDEFINED ? "by host image copy into " : "on the frame thread (no host image copy)", m_native->copy_layout != VK_IMAGE_LAYOUT_UNDEFINED ? layoutName(m_native->copy_layout) : "");
    }
    VmaAllocatorCreateInfo info = {};
    info.vulkanApiVersion = VK_API_VERSION_1_3; // what sokol_app creates the instance with
    info.instance = reinterpret_cast<VkInstance>(device.instance);
    info.physicalDevice = reinterpret_cast<VkPhysicalDevice>(device.physical_device);
    info.device = reinterpret_cast<VkDevice>(device.device);
    // A new block is one vkAllocateMemory, ~10 us per MB here (VMA's default 256 MB block cost
    // 1.6-4.7 ms, in the frame that needed it). 64 MB caps that near 1 ms and still
    // sub-allocates anything up to half a block (a 2048^2 RGBA texture with mips is 22 MB).
    info.preferredLargeHeapBlockSize = VkDeviceSize{64} << 20;
    if (vmaCreateAllocator(&info, &m_vma) != VK_SUCCESS) {
        RLOG(LL_ERROR, "gpu: VMA allocator creation failed; resources fall back to sokol's own allocations");
        m_vma = nullptr;
        return;
    }
    g_active.store(this);
}

ResourceAllocator::~ResourceAllocator() {
    ResourceAllocator* self = this;
    g_active.compare_exchange_strong(self, nullptr);
    if (m_vma == nullptr) {
        return;
    }
    const u64 live = m_live.load(std::memory_order_relaxed);
    if (live != 0) {
        // Destroying the allocator under them would be a use-after-free; leaking is the safe failure.
        RLOG(LL_ERROR, "gpu: %llu VMA resource(s) still alive at shutdown; leaking the allocator", static_cast<unsigned long long>(live));
        return;
    }
    vmaDestroyAllocator(m_vma);
}

ResourceAllocator* ResourceAllocator::active() {
    return g_active.load(std::memory_order_acquire);
}

bool ResourceAllocator::handles(const sg_buffer_desc& desc) {
    const sg_buffer_usage& usage = desc.usage;
    const bool immutable = usage.immutable || !(usage.write_transient || usage.dynamic_update);
    return immutable && !usage.write_unsealed && !usage.storage_buffer && !desc.vk_external_memory && desc.vk_buffer == nullptr &&
           desc.data.ptr != nullptr;
}

bool ResourceAllocator::handles(const sg_image_desc& desc) {
    const sg_image_usage& usage = desc.usage;
    const bool immutable = usage.immutable || !(usage.write_transient || usage.dynamic_update);
    const bool attachment = usage.color_attachment || usage.resolve_attachment || usage.depth_stencil_attachment;
    return immutable && !usage.write_unsealed && !usage.storage_image && !attachment && desc.sample_count <= 1 && desc.vk_image == nullptr &&
           desc.data.mip_levels[0].ptr != nullptr;
}

BufferHandle ResourceAllocator::tryMakeBuffer(const sg_buffer_desc& desc) {
    if (m_vma == nullptr) {
        return nullptr;
    }
    VkBufferCreateInfo create_info = {};
    sg_vk_buffer_create_info(&desc, &create_info);
    VmaAllocationCreateInfo allocation_info = {};
    allocation_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    if (vmaCreateBuffer(m_vma, &create_info, &allocation_info, &buffer, &allocation, nullptr) != VK_SUCCESS) {
        return nullptr;
    }
    Release* memory = new Release{.vma = m_vma, .buffer = buffer, .allocation = allocation, .live = &m_live};
    m_live.fetch_add(1, std::memory_order_relaxed);

    sg_buffer_desc injected = desc;
    injected.vk_buffer = reinterpret_cast<const void*>(buffer);
    const sg_buffer id = sg_make_buffer(&injected);
    if (id.id == SG_INVALID_ID || sg_query_buffer_state(id) == SG_RESOURCESTATE_FAILED) {
        if (id.id != SG_INVALID_ID) {
            sg_destroy_buffer(id);
        }
        sg_vk_defer_release(release, memory); // sokol may have recorded a copy into it already
        return nullptr;
    }
    return own<BufferHandle, sg_buffer, sg_destroy_buffer>(id, memory);
}

ImageHandle ResourceAllocator::tryMakeImage(const sg_image_desc& desc) {
    if (m_vma == nullptr) {
        return nullptr;
    }
    VkImageCreateInfo create_info = {};
    sg_vk_image_create_info(&desc, &create_info);
    VmaAllocationCreateInfo allocation_info = {};
    allocation_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    if (vmaCreateImage(m_vma, &create_info, &allocation_info, &image, &allocation, nullptr) != VK_SUCCESS) {
        return nullptr;
    }
    Release* memory = new Release{.vma = m_vma, .image = image, .allocation = allocation, .live = &m_live};
    m_live.fetch_add(1, std::memory_order_relaxed);

    sg_image_desc injected = desc;
    injected.vk_image = reinterpret_cast<const void*>(image);
    const sg_image id = sg_make_image(&injected);
    if (id.id == SG_INVALID_ID || sg_query_image_state(id) == SG_RESOURCESTATE_FAILED) {
        if (id.id != SG_INVALID_ID) {
            sg_destroy_image(id);
        }
        sg_vk_defer_release(release, memory);
        return nullptr;
    }
    return own<ImageHandle, sg_image, sg_destroy_image>(id, memory);
}

PreparedBuffer ResourceAllocator::prepareBuffer(const sg_buffer_desc& desc) {
    if (m_vma == nullptr || !m_native->prepare || !handles(desc)) {
        return {};
    }
    VkBufferCreateInfo create_info = {};
    sg_vk_buffer_create_info(&desc, &create_info);
    if (desc.data.size == 0 || desc.data.size > create_info.size) {
        return {};
    }
    // Device-local and host-visible: the resizable-BAR heap, written straight from here. Without
    // resizable BAR that heap is 256 MB; when it is full this fails and the frame thread uploads.
    VmaAllocationCreateInfo allocation_info = {};
    allocation_info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    allocation_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    allocation_info.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    VmaAllocationInfo info = {};
    if (vmaCreateBuffer(m_vma, &create_info, &allocation_info, &buffer, &allocation, &info) != VK_SUCCESS) {
        return {};
    }
    Release* memory = new Release{.vma = m_vma, .buffer = buffer, .allocation = allocation, .live = &m_live};
    m_live.fetch_add(1, std::memory_order_relaxed);
    // Write-combined memory: one sequential write, never read back. The submission that first
    // uses it makes host writes visible to the GPU; the flush is a no-op on coherent memory.
    std::memcpy(info.pMappedData, desc.data.ptr, desc.data.size);
    if (vmaFlushAllocation(m_vma, allocation, 0, VK_WHOLE_SIZE) != VK_SUCCESS) {
        discard(memory);
        return {};
    }
    PreparedBuffer prepared;
    prepared.m_memory = memory;
    prepared.m_desc = desc;
    prepared.m_desc.data = {};
    return prepared;
}

PreparedImage ResourceAllocator::prepareImage(const sg_image_desc& desc) {
    if (m_vma == nullptr || m_native->copy_layout == VK_IMAGE_LAYOUT_UNDEFINED || !handles(desc)) {
        return {};
    }
    if ((desc.type != _SG_IMAGETYPE_DEFAULT && desc.type != SG_IMAGETYPE_2D) || desc.num_slices > 1) {
        return {};
    }
    VkImageCreateInfo create_info = {};
    sg_vk_image_create_info(&desc, &create_info);
    create_info.usage |= VK_IMAGE_USAGE_HOST_TRANSFER_BIT_EXT;
    if (!m_native->hostCopyable(create_info)) {
        return {};
    }
    // Every mip must be there and exactly the size sokol would demand, or the copy reads past it.
    const sg_pixel_format format = desc.pixel_format == _SG_PIXELFORMAT_DEFAULT ? SG_PIXELFORMAT_RGBA8 : desc.pixel_format;
    std::array<VkMemoryToImageCopyEXT, SG_MAX_MIPMAPS> regions = {};
    const u32 mips = create_info.mipLevels;
    for (u32 mip = 0; mip < mips; mip++) {
        const u32 width = std::max(create_info.extent.width >> mip, 1u);
        const u32 height = std::max(create_info.extent.height >> mip, 1u);
        const sg_range& data = desc.data.mip_levels[mip];
        const int expected = sg_query_surface_pitch(format, static_cast<int>(width), static_cast<int>(height), 1);
        if (data.ptr == nullptr || static_cast<int>(data.size) != expected) {
            return {};
        }
        regions[mip] = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_TO_IMAGE_COPY_EXT,
            .pHostPointer = data.ptr,
            .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .mipLevel = mip, .baseArrayLayer = 0, .layerCount = 1},
            .imageExtent = {width, height, 1},
        };
    }

    VmaAllocationCreateInfo allocation_info = {};
    allocation_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    if (vmaCreateImage(m_vma, &create_info, &allocation_info, &image, &allocation, nullptr) != VK_SUCCESS) {
        return {};
    }
    Release* memory = new Release{.vma = m_vma, .image = image, .allocation = allocation, .live = &m_live};
    m_live.fetch_add(1, std::memory_order_relaxed);

    // Host-side layout changes and copies: no command buffer, no queue. The image is ours alone
    // until sokol wraps it, and the submission that first samples it makes the writes visible.
    const VkImageSubresourceRange all = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = mips, .layerCount = 1};
    VkHostImageLayoutTransitionInfoEXT transition = {
        .sType = VK_STRUCTURE_TYPE_HOST_IMAGE_LAYOUT_TRANSITION_INFO_EXT,
        .image = image,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = m_native->copy_layout,
        .subresourceRange = all,
    };
    const VkCopyMemoryToImageInfoEXT copy = {
        .sType = VK_STRUCTURE_TYPE_COPY_MEMORY_TO_IMAGE_INFO_EXT,
        .dstImage = image,
        .dstImageLayout = m_native->copy_layout,
        .regionCount = mips,
        .pRegions = regions.data(),
    };
    bool ok = m_native->transition_image_layout(m_native->device, 1, &transition) == VK_SUCCESS &&
              m_native->copy_memory_to_image(m_native->device, &copy) == VK_SUCCESS;
    if (ok && m_native->copy_layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        transition.oldLayout = m_native->copy_layout;
        transition.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        ok = m_native->transition_image_layout(m_native->device, 1, &transition) == VK_SUCCESS;
    }
    if (!ok) {
        discard(memory);
        return {};
    }
    PreparedImage prepared;
    prepared.m_memory = memory;
    prepared.m_desc = desc;
    prepared.m_desc.data = {};
    return prepared;
}

BufferHandle ResourceAllocator::wrap(PreparedBuffer&& prepared) {
    Release* memory = static_cast<Release*>(std::exchange(prepared.m_memory, nullptr));
    sg_buffer_desc desc = prepared.m_desc;
    desc.vk_buffer = reinterpret_cast<const void*>(memory->buffer); // no data: already filled
    const sg_buffer id = sg_make_buffer(&desc);
    if (id.id == SG_INVALID_ID || sg_query_buffer_state(id) == SG_RESOURCESTATE_FAILED) {
        RLOG(LL_ERROR, "gpu: could not wrap prepared buffer \"%s\"", desc.label != nullptr ? desc.label : "");
        if (id.id != SG_INVALID_ID) {
            sg_destroy_buffer(id);
        }
        sg_vk_defer_release(release, memory);
        return nullptr;
    }
    return own<BufferHandle, sg_buffer, sg_destroy_buffer>(id, memory);
}

ImageHandle ResourceAllocator::wrap(PreparedImage&& prepared) {
    Release* memory = static_cast<Release*>(std::exchange(prepared.m_memory, nullptr));
    sg_image_desc desc = prepared.m_desc;
    desc.vk_image = reinterpret_cast<const void*>(memory->image); // no data: starts in sokol's texture state
    const sg_image id = sg_make_image(&desc);
    if (id.id == SG_INVALID_ID || sg_query_image_state(id) == SG_RESOURCESTATE_FAILED) {
        RLOG(LL_ERROR, "gpu: could not wrap prepared image \"%s\"", desc.label != nullptr ? desc.label : "");
        if (id.id != SG_INVALID_ID) {
            sg_destroy_image(id);
        }
        sg_vk_defer_release(release, memory);
        return nullptr;
    }
    return own<ImageHandle, sg_image, sg_destroy_image>(id, memory);
}

bool ResourceAllocator::prepares() const {
    return m_vma != nullptr && m_native->prepare;
}

void ResourceAllocator::discard(void* memory) {
    release(memory);
}

ResourceAllocator::Stats ResourceAllocator::stats() const {
    Stats stats;
    if (m_vma == nullptr) {
        return stats;
    }
    VmaTotalStatistics total = {};
    vmaCalculateStatistics(m_vma, &total);
    stats.allocations = total.total.statistics.allocationCount;
    stats.blocks = total.total.statistics.blockCount;
    stats.allocated_bytes = total.total.statistics.allocationBytes;
    stats.block_bytes = total.total.statistics.blockBytes;
    return stats;
}

} // namespace gpu
