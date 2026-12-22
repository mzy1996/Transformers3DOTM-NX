#include "t3dotm_vk_rt_ops.h"

#include <rex/ui/vulkan/device.h>

#include "t3dotm_vk_image.h"

namespace t3dotm::vk {
namespace {

bool HasStencil(VkFormat format) {
  return format == VK_FORMAT_D16_UNORM_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT ||
         format == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

VkImageSubresourceRange FullRange(const T3dotmVkImage& image) {
  VkImageSubresourceRange range{};
  range.aspectMask = T3dotmVkImageAspectMask(image);
  range.baseMipLevel = 0;
  range.levelCount = image.mip_levels;
  range.baseArrayLayer = 0;
  range.layerCount = image.array_layers;
  return range;
}

}  // namespace

VkImageAspectFlags T3dotmVkImageAspectMask(const T3dotmVkImage& image) {
  if (!image.depth) return VK_IMAGE_ASPECT_COLOR_BIT;
  return VK_IMAGE_ASPECT_DEPTH_BIT |
         (HasStencil(image.format) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
}

void T3dotmVkCmdTransitionImage(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                             T3dotmVkImage& image, VkImageLayout new_layout) {
  if (!device || !image.image) return;
  if (image.layout == new_layout &&
      new_layout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL) return;
  const VkImageLayout old_layout = image.layout;
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.oldLayout = old_layout;
  barrier.newLayout = new_layout;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image.image;
  barrier.subresourceRange = FullRange(image);
  barrier.srcAccessMask =
      old_layout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : (VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
  barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  device->functions().vkCmdPipelineBarrier(
      cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
      nullptr, 1, &barrier);
  image.layout = new_layout;
}

void T3dotmVkCmdClearColorImage(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                             T3dotmVkImage& image, const VkClearColorValue& color) {
  if (!device || image.depth || !image.image) return;
  if (image.layout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
    T3dotmVkCmdTransitionImage(device, cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  }
  const VkImageSubresourceRange range = FullRange(image);
  device->functions().vkCmdClearColorImage(cmd, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                            &color, 1, &range);
}

void T3dotmVkCmdClearDepthStencilImage(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                                    T3dotmVkImage& image, const VkClearDepthStencilValue& value) {
  if (!device || !image.depth || !image.image) return;
  if (image.layout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
    T3dotmVkCmdTransitionImage(device, cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  }
  const VkImageSubresourceRange range = FullRange(image);
  // The SDK's fixed VulkanDevice::Functions table omits this core 1.0 command; fetch it once.
  static PFN_vkCmdClearDepthStencilImage clear_depth = nullptr;
  if (!clear_depth) {
    clear_depth = reinterpret_cast<PFN_vkCmdClearDepthStencilImage>(
        device->vulkan_instance()->functions().vkGetDeviceProcAddr(
            device->device(), "vkCmdClearDepthStencilImage"));
  }
  if (clear_depth) {
    clear_depth(cmd, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &range);
  }
}

void T3dotmVkCmdClearColorRect(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                            T3dotmVkImage& image, const VkClearColorValue& color, int32_t x, int32_t y,
                            uint32_t width, uint32_t height) {
  if (!device || !image.alive || image.depth || !width || !height) return;
  if (image.layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
    T3dotmVkCmdTransitionImage(device, cmd, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  }
  VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  attachment.imageView = image.view;
  attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering.renderArea = {{0, 0}, {image.extent.width, image.extent.height}};
  rendering.layerCount = image.array_layers;
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachments = &attachment;
  device->functions().vkCmdBeginRendering(cmd, &rendering);
  VkClearAttachment clear_attachment{};
  clear_attachment.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  clear_attachment.colorAttachment = 0;
  clear_attachment.clearValue.color = color;
  VkClearRect clear_rect{};
  clear_rect.rect = {{x, y}, {width, height}};
  clear_rect.baseArrayLayer = 0;
  clear_rect.layerCount = image.array_layers;
  device->functions().vkCmdClearAttachments(cmd, 1, &clear_attachment, 1, &clear_rect);
  device->functions().vkCmdEndRendering(cmd);
}

void T3dotmVkCmdClearDepthStencilRect(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                                   T3dotmVkImage& image, const VkClearDepthStencilValue& value, int32_t x,
                                   int32_t y, uint32_t width, uint32_t height) {
  if (!device || !image.alive || !image.depth || !width || !height) return;
  T3dotmVkCmdTransitionImage(device, cmd, image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
  VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  attachment.imageView = image.view;
  attachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering.renderArea = {{0, 0}, {image.extent.width, image.extent.height}};
  rendering.layerCount = image.array_layers;
  rendering.pDepthAttachment = &attachment;
  const VkImageAspectFlags aspects = T3dotmVkImageAspectMask(image);
  if (aspects & VK_IMAGE_ASPECT_STENCIL_BIT) rendering.pStencilAttachment = &attachment;
  device->functions().vkCmdBeginRendering(cmd, &rendering);
  VkClearAttachment clear_attachment{};
  clear_attachment.aspectMask = aspects;
  clear_attachment.clearValue.depthStencil = value;
  VkClearRect clear_rect{};
  clear_rect.rect = {{x, y}, {width, height}};
  clear_rect.baseArrayLayer = 0;
  clear_rect.layerCount = image.array_layers;
  device->functions().vkCmdClearAttachments(cmd, 1, &clear_attachment, 1, &clear_rect);
  device->functions().vkCmdEndRendering(cmd);
}

}  // namespace t3dotm::vk
