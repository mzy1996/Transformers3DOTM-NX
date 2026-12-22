// Host-visible staging buffer + image-to-buffer copy for VulkanT3dotm target readback/probing.
#pragma once

#include <cstdint>
#include <string>

#include <rex/ui/vulkan/api.h>

namespace rex::ui::vulkan {
class VulkanDevice;
}
namespace t3dotm::vk {
struct T3dotmVkImage;
}

namespace t3dotm::vk {

struct T3dotmVkReadbackBuffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
  void* mapped = nullptr;
};

bool CreateT3dotmVkReadbackBuffer(const rex::ui::vulkan::VulkanDevice* device, VkDeviceSize size,
                               T3dotmVkReadbackBuffer& out, std::string& error);
void DestroyT3dotmVkReadbackBuffer(const rex::ui::vulkan::VulkanDevice* device,
                                T3dotmVkReadbackBuffer& buffer);

// Transitions the image to TRANSFER_SRC_OPTIMAL (updating image.layout) and copies one mip/layer
// to buffer offset 0. The caller submits/waits before reading buffer.mapped.
void T3dotmVkCmdCopyImageToReadback(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                                 T3dotmVkImage& image, VkDeviceSize buffer_size,
                                 VkBuffer destination, uint32_t mip_level = 0,
                                 uint32_t array_layer = 0);

}  // namespace t3dotm::vk
