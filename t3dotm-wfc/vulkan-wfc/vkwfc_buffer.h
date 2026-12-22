// Small host-visible coherent Vulkan buffer helper for VulkanWfc draw data (guest vertices,
// indices, dynamic UBO rows). Persistent mapped for the buffer lifetime.
#pragma once

#include <cstdint>
#include <string>

#include <rex/ui/vulkan/api.h>

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vkwfc {

struct WfcVkHostBuffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
  void* mapped = nullptr;
  VkBufferUsageFlags usage = 0;
};

bool CreateWfcVkHostBuffer(const rex::ui::vulkan::VulkanDevice* device, VkDeviceSize size,
                           VkBufferUsageFlags usage, WfcVkHostBuffer& out, std::string& error);
void DestroyWfcVkHostBuffer(const rex::ui::vulkan::VulkanDevice* device, WfcVkHostBuffer& buffer);

// v181: recycle the short-lived draw buffers. Release is only called after the submission that
// used the buffer has been fenced (WFC Flush waits for it). Acquire may return a larger older
// allocation; callers still write/bind only the requested range.
bool AcquireWfcVkHostBuffer(const rex::ui::vulkan::VulkanDevice* device, VkDeviceSize size,
                            VkBufferUsageFlags usage, WfcVkHostBuffer& out, std::string& error);
void ReleaseWfcVkHostBuffer(const rex::ui::vulkan::VulkanDevice* device, WfcVkHostBuffer& buffer);

}  // namespace t3dotm::vkwfc
