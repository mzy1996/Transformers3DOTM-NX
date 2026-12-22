// VulkanT3dotm render-target images. This is the first piece of VulkanT3dotmRenderer's resource layer:
// an owned VkImage + VkDeviceMemory + VkImageView that later gets mapped 1:1 from a T3DOTM render
// target key (base, format, pitch) or a resolved texture address.
#pragma once

#include <cstdint>
#include <string>

#include <rex/ui/vulkan/api.h>

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vk {

struct T3dotmVkImageDesc {
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkExtent3D extent{1, 1, 1};
  uint32_t mip_levels = 1;
  uint32_t array_layers = 1;
  VkImageType image_type = VK_IMAGE_TYPE_2D;
  VkImageViewType view_type = VK_IMAGE_VIEW_TYPE_2D;
  VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  bool depth = false;
};

struct T3dotmVkImage {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkExtent3D extent{};
  uint32_t mip_levels = 1;
  uint32_t array_layers = 1;
  VkImageViewType view_type = VK_IMAGE_VIEW_TYPE_2D;
  bool depth = false;
  bool alive = false;
  // Current layout as tracked by the new backend's command recording helpers.
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  // Mirrors ImagenDk::serie / version: descriptor-cache invalidation and resolved-texture version.
  uint64_t serial = 0;
  uint64_t version = 0;
};

// Creates and owns a device-local image with an initial VK_IMAGE_LAYOUT_UNDEFINED. On failure the
// out parameter is left empty (but any partially allocated object is released).
bool CreateT3dotmVkImage(const rex::ui::vulkan::VulkanDevice* device, const T3dotmVkImageDesc& desc,
                      T3dotmVkImage& image, std::string& error);
void DestroyT3dotmVkImage(const rex::ui::vulkan::VulkanDevice* device, T3dotmVkImage& image);

}  // namespace t3dotm::vk
