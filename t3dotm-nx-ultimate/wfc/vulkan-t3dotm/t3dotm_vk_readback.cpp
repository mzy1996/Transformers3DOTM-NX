#include "t3dotm_vk_readback.h"

#include <rex/ui/vulkan/device.h>

#include "t3dotm_vk_image.h"
#include "t3dotm_vk_rt_ops.h"

namespace t3dotm::vk {
namespace {

std::string Step(const char* name, VkResult result) {
  return std::string(name) + " (VkResult " + std::to_string(int(result)) + ")";
}

uint32_t HostVisibleCoherentType(const VkPhysicalDeviceMemoryProperties& props, uint32_t bits) {
  for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
    const VkMemoryPropertyFlags flags = props.memoryTypes[i].propertyFlags;
    if ((bits & (1u << i)) &&
        (flags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
            (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
      return i;
    }
  }
  return UINT32_MAX;
}

}  // namespace

bool CreateT3dotmVkReadbackBuffer(const rex::ui::vulkan::VulkanDevice* device, VkDeviceSize size,
                               T3dotmVkReadbackBuffer& out, std::string& error) {
  out = T3dotmVkReadbackBuffer{};
  if (!device || !size) {
    error = "CreateT3dotmVkReadbackBuffer: invalid device/size";
    return false;
  }
  const auto& fn = device->functions();
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = size;
  info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkResult vr = fn.vkCreateBuffer(device->device(), &info, nullptr, &out.buffer);
  if (vr != VK_SUCCESS) {
    error = Step("vkCreateBuffer", vr);
    return false;
  }
  VkMemoryRequirements req{};
  fn.vkGetBufferMemoryRequirements(device->device(), out.buffer, &req);
  VkPhysicalDeviceMemoryProperties props{};
  device->vulkan_instance()->functions().vkGetPhysicalDeviceMemoryProperties(
      device->physical_device(), &props);
  const uint32_t type = HostVisibleCoherentType(props, req.memoryTypeBits);
  if (type == UINT32_MAX) {
    DestroyT3dotmVkReadbackBuffer(device, out);
    error = "CreateT3dotmVkReadbackBuffer: no host-visible coherent memory type";
    return false;
  }
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = type;
  vr = fn.vkAllocateMemory(device->device(), &alloc, nullptr, &out.memory);
  if (vr != VK_SUCCESS) {
    DestroyT3dotmVkReadbackBuffer(device, out);
    error = Step("vkAllocateMemory", vr);
    return false;
  }
  vr = fn.vkBindBufferMemory(device->device(), out.buffer, out.memory, 0);
  if (vr != VK_SUCCESS) {
    DestroyT3dotmVkReadbackBuffer(device, out);
    error = Step("vkBindBufferMemory", vr);
    return false;
  }
  vr = fn.vkMapMemory(device->device(), out.memory, 0, size, 0, &out.mapped);
  if (vr != VK_SUCCESS) {
    DestroyT3dotmVkReadbackBuffer(device, out);
    error = Step("vkMapMemory", vr);
    return false;
  }
  out.size = size;
  return true;
}

void DestroyT3dotmVkReadbackBuffer(const rex::ui::vulkan::VulkanDevice* device,
                                T3dotmVkReadbackBuffer& buffer) {
  if (!device) {
    buffer = T3dotmVkReadbackBuffer{};
    return;
  }
  const auto& fn = device->functions();
  if (buffer.mapped) fn.vkUnmapMemory(device->device(), buffer.memory);
  if (buffer.buffer) fn.vkDestroyBuffer(device->device(), buffer.buffer, nullptr);
  if (buffer.memory) fn.vkFreeMemory(device->device(), buffer.memory, nullptr);
  buffer = T3dotmVkReadbackBuffer{};
}

void T3dotmVkCmdCopyImageToReadback(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                                 T3dotmVkImage& image, VkDeviceSize buffer_size, VkBuffer destination,
                                 uint32_t mip_level, uint32_t array_layer) {
  if (!device || !image.alive || !destination || mip_level >= image.mip_levels ||
      array_layer >= image.array_layers) {
    return;
  }
  T3dotmVkCmdTransitionImage(device, cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  VkBufferImageCopy region{};
  region.bufferOffset = 0;
  region.bufferRowLength = 0;
  region.bufferImageHeight = 0;
  region.imageSubresource.aspectMask = T3dotmVkImageAspectMask(image);
  region.imageSubresource.mipLevel = mip_level;
  region.imageSubresource.baseArrayLayer = array_layer;
  region.imageSubresource.layerCount = 1;
  region.imageOffset = {0, 0, 0};
  region.imageExtent = {image.extent.width, image.extent.height, 1};
  (void)buffer_size;
  device->functions().vkCmdCopyImageToBuffer(
      cmd, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination, 1, &region);
}

}  // namespace t3dotm::vk
