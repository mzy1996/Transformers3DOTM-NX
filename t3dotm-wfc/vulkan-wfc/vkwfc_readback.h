// Host-visible staging buffer + image-to-buffer copy for VulkanWfc target readback/probing.
#pragma once

#include <cstdint>
#include <string>

#include <rex/ui/vulkan/api.h>

namespace rex::ui::vulkan {
class VulkanDevice;
}
namespace t3dotm::vkwfc {
struct WfcVkImage;
}

namespace t3dotm::vkwfc {

struct WfcVkReadbackBuffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
  void* mapped = nullptr;
};

bool CreateWfcVkReadbackBuffer(const rex::ui::vulkan::VulkanDevice* device, VkDeviceSize size,
                               WfcVkReadbackBuffer& out, std::string& error);
void DestroyWfcVkReadbackBuffer(const rex::ui::vulkan::VulkanDevice* device,
                                WfcVkReadbackBuffer& buffer);

// Transitions the image to TRANSFER_SRC_OPTIMAL (updating image.layout) and copies one mip/layer
// to buffer offset 0. The caller submits/waits before reading buffer.mapped.
void WfcVkCmdCopyImageToReadback(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                                 WfcVkImage& image, VkDeviceSize buffer_size,
                                 VkBuffer destination, uint32_t mip_level = 0,
                                 uint32_t array_layer = 0);

}  // namespace t3dotm::vkwfc
