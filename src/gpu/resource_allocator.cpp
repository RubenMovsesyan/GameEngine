#include <gpu/resource_allocator.hpp>

#include <rlog.h>
#include <vulkan/vulkan.h>

#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 1
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#include <vk_mem_alloc.h>

namespace gpu {

namespace {

ResourceAllocator* g_active = nullptr; // set for the allocator's lifetime; see active()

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

} // namespace

ResourceAllocator::ResourceAllocator() {
    const sg_vk_device_info device = sg_vk_query_device_info();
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
    g_active = this;
}

ResourceAllocator::~ResourceAllocator() {
    if (g_active == this) {
        g_active = nullptr;
    }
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
    return g_active;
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
