#include "t3dotm_vk_buffer.h"

#include <vector>

#include <rex/ui/vulkan/device.h>

namespace t3dotm::vk {
namespace {

// v181: one recycler per render thread, for buffers whose submission has already been waited
// (Flush) before FirstDrawResources releases them. The v176 128MiB cap is reduced here because
// this build already runs close to the host memory limit; 1024 buffers / 32MiB is enough for
// the current one-draw-at-a-time isolated path and still helps the 64-draw pre-QuadList phase.
struct HostBufferRecycler {
  const rex::ui::vulkan::VulkanDevice* device = nullptr;
  std::vector<T3dotmVkHostBuffer> free;
  uint64_t bytes = 0;
};
thread_local HostBufferRecycler g_buffer_recycler;
constexpr size_t kMaxRecycledBuffers = 1024;
constexpr uint64_t kMaxRecycledBytes = 32ull << 20;

std::string Step(const char* name, VkResult result) {
  return std::string(name) + " (VkResult " + std::to_string(int(result)) + ")";
}

uint32_t FindHostVisibleCoherent(const VkPhysicalDeviceMemoryProperties& p, uint32_t bits) {
  for (uint32_t i = 0; i < p.memoryTypeCount; ++i) {
    const VkMemoryPropertyFlags f = p.memoryTypes[i].propertyFlags;
    if ((bits & (1u << i)) &&
        (f & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
            (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
      return i;
    }
  }
  return UINT32_MAX;
}

}  // namespace

bool AcquireT3dotmVkHostBuffer(const rex::ui::vulkan::VulkanDevice* device, VkDeviceSize size,
                            VkBufferUsageFlags usage, T3dotmVkHostBuffer& out, std::string& error) {
  HostBufferRecycler& r = g_buffer_recycler;
  if (r.device && r.device != device) {
    for (T3dotmVkHostBuffer& b : r.free) DestroyT3dotmVkHostBuffer(r.device, b);
    r.free.clear();
    r.bytes = 0;
    r.device = nullptr;
  }
  if (!r.device) r.device = device;
  size_t best = r.free.size();
  for (size_t i = 0; i < r.free.size(); ++i) {
    const T3dotmVkHostBuffer& b = r.free[i];
    if (b.usage == usage && b.size >= size &&
        (best == r.free.size() || b.size < r.free[best].size)) {
      best = i;
    }
  }
  if (best != r.free.size()) {
    out = r.free[best];
    r.bytes -= out.size;
    r.free[best] = r.free.back();
    r.free.pop_back();
    error.clear();
    return true;
  }
  return CreateT3dotmVkHostBuffer(device, size, usage, out, error);
}

void ReleaseT3dotmVkHostBuffer(const rex::ui::vulkan::VulkanDevice* device, T3dotmVkHostBuffer& buffer) {
  if (!device || !buffer.buffer || !buffer.memory) return;
  HostBufferRecycler& r = g_buffer_recycler;
  if ((r.device && r.device != device) || r.free.size() >= kMaxRecycledBuffers ||
      r.bytes + buffer.size > kMaxRecycledBytes) {
    DestroyT3dotmVkHostBuffer(device, buffer);
    return;
  }
  r.device = device;
  r.bytes += buffer.size;
  r.free.push_back(buffer);
  buffer = T3dotmVkHostBuffer{};
}

bool CreateT3dotmVkHostBuffer(const rex::ui::vulkan::VulkanDevice* device, VkDeviceSize size,
                           VkBufferUsageFlags usage, T3dotmVkHostBuffer& out, std::string& error) {
  out = T3dotmVkHostBuffer{};
  error.clear();
  if (!device || !size || !usage) {
    error = "CreateT3dotmVkHostBuffer: invalid arguments";
    return false;
  }
  const auto& fn = device->functions();
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = size;
  info.usage = usage;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkResult vr = fn.vkCreateBuffer(device->device(), &info, nullptr, &out.buffer);
  if (vr != VK_SUCCESS) {
    error = Step("vkCreateBuffer", vr);
    return false;
  }
  VkMemoryRequirements req{};
  fn.vkGetBufferMemoryRequirements(device->device(), out.buffer, &req);
  // v181: immutable per device; avoid a physical-device query for every transient draw buffer.
  thread_local const rex::ui::vulkan::VulkanDevice* props_device = nullptr;
  thread_local VkPhysicalDeviceMemoryProperties props{};
  if (props_device != device) {
    props = {};
    device->vulkan_instance()->functions().vkGetPhysicalDeviceMemoryProperties(
        device->physical_device(), &props);
    props_device = device;
  }
  const uint32_t type = FindHostVisibleCoherent(props, req.memoryTypeBits);
  if (type == UINT32_MAX) {
    DestroyT3dotmVkHostBuffer(device, out);
    error = "CreateT3dotmVkHostBuffer: no host-visible coherent memory type";
    return false;
  }
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = type;
  vr = fn.vkAllocateMemory(device->device(), &alloc, nullptr, &out.memory);
  if (vr != VK_SUCCESS) {
    DestroyT3dotmVkHostBuffer(device, out);
    error = Step("vkAllocateMemory", vr);
    return false;
  }
  vr = fn.vkBindBufferMemory(device->device(), out.buffer, out.memory, 0);
  if (vr != VK_SUCCESS) {
    DestroyT3dotmVkHostBuffer(device, out);
    error = Step("vkBindBufferMemory", vr);
    return false;
  }
  vr = fn.vkMapMemory(device->device(), out.memory, 0, VK_WHOLE_SIZE, 0, &out.mapped);
  if (vr != VK_SUCCESS) {
    DestroyT3dotmVkHostBuffer(device, out);
    error = Step("vkMapMemory", vr);
    return false;
  }
  out.size = size;
  out.usage = usage;
  return true;
}

void DestroyT3dotmVkHostBuffer(const rex::ui::vulkan::VulkanDevice* device, T3dotmVkHostBuffer& buffer) {
  if (!device) {
    buffer = T3dotmVkHostBuffer{};
    return;
  }
  const auto& fn = device->functions();
  if (buffer.mapped) fn.vkUnmapMemory(device->device(), buffer.memory);
  if (buffer.buffer) fn.vkDestroyBuffer(device->device(), buffer.buffer, nullptr);
  if (buffer.memory) fn.vkFreeMemory(device->device(), buffer.memory, nullptr);
  buffer = T3dotmVkHostBuffer{};
}

}  // namespace t3dotm::vk
