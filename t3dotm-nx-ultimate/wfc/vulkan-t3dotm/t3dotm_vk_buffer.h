// Small host-visible coherent Vulkan buffer helper for VulkanT3dotm draw data (guest vertices,
// indices, dynamic UBO rows). Persistent mapped for the buffer lifetime.
#pragma once

#include <cstdint>
#include <string>

#include <rex/ui/vulkan/api.h>

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vk {

struct T3dotmVkHostBuffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
  void* mapped = nullptr;
  VkBufferUsageFlags usage = 0;
};

bool CreateT3dotmVkHostBuffer(const rex::ui::vulkan::VulkanDevice* device, VkDeviceSize size,
                           VkBufferUsageFlags usage, T3dotmVkHostBuffer& out, std::string& error);
void DestroyT3dotmVkHostBuffer(const rex::ui::vulkan::VulkanDevice* device, T3dotmVkHostBuffer& buffer);

// v181: recycle the short-lived draw buffers. Release is only called after the submission that
// used the buffer has been fenced (T3DOTM Flush waits for it). Acquire may return a larger older
// allocation; callers still write/bind only the requested range.
bool AcquireT3dotmVkHostBuffer(const rex::ui::vulkan::VulkanDevice* device, VkDeviceSize size,
                            VkBufferUsageFlags usage, T3dotmVkHostBuffer& out, std::string& error);
void ReleaseT3dotmVkHostBuffer(const rex::ui::vulkan::VulkanDevice* device, T3dotmVkHostBuffer& buffer);

}  // namespace t3dotm::vk
