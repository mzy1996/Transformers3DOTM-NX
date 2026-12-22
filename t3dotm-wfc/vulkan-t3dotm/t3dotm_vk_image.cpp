#include "t3dotm_vk_image.h"

#include <cstdint>
#include <string>

#include <rex/ui/vulkan/device.h>

namespace t3dotm::vk {
namespace {

std::string StepText(const char* step, VkResult result) {
  return std::string(step) + " (VkResult " + std::to_string(static_cast<int>(result)) + ")";
}

uint32_t FindDeviceLocalType(const VkPhysicalDeviceMemoryProperties& props, uint32_t bits) {
  for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
    if ((bits & (1u << i)) &&
        (props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ==
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) {
      return i;
    }
  }
  return UINT32_MAX;
}

bool FormatHasStencil(VkFormat format) {
  return format == VK_FORMAT_D16_UNORM_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT ||
         format == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

}  // namespace

bool CreateT3dotmVkImage(const rex::ui::vulkan::VulkanDevice* device, const T3dotmVkImageDesc& desc,
                      T3dotmVkImage& out, std::string& error) {
  out = T3dotmVkImage{};
  error.clear();
  if (!device || device->device() == VK_NULL_HANDLE) {
    error = "CreateT3dotmVkImage: null VulkanDevice";
    return false;
  }
  if (desc.format == VK_FORMAT_UNDEFINED || !desc.extent.width || !desc.extent.height ||
      !desc.extent.depth || !desc.mip_levels || !desc.array_layers) {
    error = "CreateT3dotmVkImage: invalid description";
    return false;
  }
  const auto& fn = device->functions();
  VkDevice vk_device = device->device();

  VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image_info.imageType = desc.image_type;
  image_info.format = desc.format;
  image_info.extent = desc.extent;
  image_info.mipLevels = desc.mip_levels;
  image_info.arrayLayers = desc.array_layers;
  image_info.samples = VK_SAMPLE_COUNT_1_BIT;
  image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
  image_info.usage = desc.usage;
  image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkResult vr = fn.vkCreateImage(vk_device, &image_info, nullptr, &out.image);
  if (vr != VK_SUCCESS) {
    error = StepText("vkCreateImage", vr);
    out = T3dotmVkImage{};
    return false;
  }

  VkMemoryRequirements requirements{};
  fn.vkGetImageMemoryRequirements(vk_device, out.image, &requirements);
  VkPhysicalDeviceMemoryProperties memory_props{};
  device->vulkan_instance()->functions().vkGetPhysicalDeviceMemoryProperties(
      device->physical_device(), &memory_props);
  const uint32_t memory_type = FindDeviceLocalType(memory_props, requirements.memoryTypeBits);
  if (memory_type == UINT32_MAX) {
    DestroyT3dotmVkImage(device, out);
    error = "CreateT3dotmVkImage: no device-local memory type";
    return false;
  }
  VkMemoryAllocateInfo allocate_info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  allocate_info.allocationSize = requirements.size;
  allocate_info.memoryTypeIndex = memory_type;
  vr = fn.vkAllocateMemory(vk_device, &allocate_info, nullptr, &out.memory);
  if (vr != VK_SUCCESS) {
    DestroyT3dotmVkImage(device, out);
    error = StepText("vkAllocateMemory", vr);
    return false;
  }
  vr = fn.vkBindImageMemory(vk_device, out.image, out.memory, 0);
  if (vr != VK_SUCCESS) {
    DestroyT3dotmVkImage(device, out);
    error = StepText("vkBindImageMemory", vr);
    return false;
  }

  VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view_info.image = out.image;
  view_info.viewType = desc.view_type;
  view_info.format = desc.format;
  view_info.subresourceRange.aspectMask = desc.depth
                                              ? (VK_IMAGE_ASPECT_DEPTH_BIT |
                                                 (FormatHasStencil(desc.format)
                                                      ? VK_IMAGE_ASPECT_STENCIL_BIT
                                                      : 0))
                                              : VK_IMAGE_ASPECT_COLOR_BIT;
  view_info.subresourceRange.baseMipLevel = 0;
  view_info.subresourceRange.levelCount = desc.mip_levels;
  view_info.subresourceRange.baseArrayLayer = 0;
  view_info.subresourceRange.layerCount = desc.array_layers;
  vr = fn.vkCreateImageView(vk_device, &view_info, nullptr, &out.view);
  if (vr != VK_SUCCESS) {
    DestroyT3dotmVkImage(device, out);
    error = StepText("vkCreateImageView", vr);
    return false;
  }

  out.format = desc.format;
  out.extent = desc.extent;
  out.mip_levels = desc.mip_levels;
  out.array_layers = desc.array_layers;
  out.view_type = desc.view_type;
  out.depth = desc.depth;
  out.layout = VK_IMAGE_LAYOUT_UNDEFINED;
  out.alive = true;
  return true;
}

void DestroyT3dotmVkImage(const rex::ui::vulkan::VulkanDevice* device, T3dotmVkImage& image) {
  if (!device || device->device() == VK_NULL_HANDLE) {
    image = T3dotmVkImage{};
    return;
  }
  const auto& fn = device->functions();
  VkDevice vk_device = device->device();
  if (image.view) fn.vkDestroyImageView(vk_device, image.view, nullptr);
  if (image.image) fn.vkDestroyImage(vk_device, image.image, nullptr);
  if (image.memory) fn.vkFreeMemory(vk_device, image.memory, nullptr);
  image = T3dotmVkImage{};
}

}  // namespace t3dotm::vk
