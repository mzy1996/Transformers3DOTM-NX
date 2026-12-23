// Image operations for the VulkanT3dotm render-target layer: layout tracking + full-subresource
// clears, recorded on a T3dotmVkCommandRecorder command buffer. Conservative ALL_COMMANDS barriers
// are used for now; they can be narrowed once the draw path is live.
#pragma once

#include <rex/ui/vulkan/api.h>

namespace rex::ui::vulkan {
class VulkanDevice;
}
namespace t3dotm::vk {
struct T3dotmVkImage;
}

namespace t3dotm::vk {

VkImageAspectFlags T3dotmVkImageAspectMask(const T3dotmVkImage& image);

// Adds an image memory barrier from image.layout to new_layout and updates image.layout.
void T3dotmVkCmdTransitionImage(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                             T3dotmVkImage& image, VkImageLayout new_layout);

// Transitions to TRANSFER_DST_OPTIMAL if needed, then records vkCmdClearColorImage for all
// mip levels/layers. The image stays in TRANSFER_DST_OPTIMAL afterwards.
void T3dotmVkCmdClearColorImage(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                             T3dotmVkImage& image, const VkClearColorValue& color);

// Same for depth/stencil; clears every aspect present in the target's format.
void T3dotmVkCmdClearDepthStencilImage(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                                    T3dotmVkImage& image, const VkClearDepthStencilValue& value);

// Rect clears through a short dynamic-rendering pass (loadOp=LOAD + vkCmdClearAttachments),
// matching D3D scissor/rectangle clear semantics. Coordinates are clamped by the caller.
void T3dotmVkCmdClearColorRect(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                            T3dotmVkImage& image, const VkClearColorValue& color, int32_t x, int32_t y,
                            uint32_t width, uint32_t height);
void T3dotmVkCmdClearDepthStencilRect(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                                   T3dotmVkImage& image, const VkClearDepthStencilValue& value, int32_t x,
                                   int32_t y, uint32_t width, uint32_t height);

}  // namespace t3dotm::vk
