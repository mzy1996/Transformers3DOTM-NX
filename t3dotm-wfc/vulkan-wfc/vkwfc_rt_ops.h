// Image operations for the VulkanWfc render-target layer: layout tracking + full-subresource
// clears, recorded on a WfcVkCommandRecorder command buffer. Conservative ALL_COMMANDS barriers
// are used for now; they can be narrowed once the draw path is live.
#pragma once

#include <rex/ui/vulkan/api.h>

namespace rex::ui::vulkan {
class VulkanDevice;
}
namespace t3dotm::vkwfc {
struct WfcVkImage;
}

namespace t3dotm::vkwfc {

VkImageAspectFlags WfcVkImageAspectMask(const WfcVkImage& image);

// Adds an image memory barrier from image.layout to new_layout and updates image.layout.
void WfcVkCmdTransitionImage(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                             WfcVkImage& image, VkImageLayout new_layout);

// Transitions to TRANSFER_DST_OPTIMAL if needed, then records vkCmdClearColorImage for all
// mip levels/layers. The image stays in TRANSFER_DST_OPTIMAL afterwards.
void WfcVkCmdClearColorImage(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                             WfcVkImage& image, const VkClearColorValue& color);

// Same for depth/stencil; clears every aspect present in the target's format.
void WfcVkCmdClearDepthStencilImage(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                                    WfcVkImage& image, const VkClearDepthStencilValue& value);

// Rect clears through a short dynamic-rendering pass (loadOp=LOAD + vkCmdClearAttachments),
// matching D3D scissor/rectangle clear semantics. Coordinates are clamped by the caller.
void WfcVkCmdClearColorRect(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                            WfcVkImage& image, const VkClearColorValue& color, int32_t x, int32_t y,
                            uint32_t width, uint32_t height);
void WfcVkCmdClearDepthStencilRect(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                                   WfcVkImage& image, const VkClearDepthStencilValue& value, int32_t x,
                                   int32_t y, uint32_t width, uint32_t height);

}  // namespace t3dotm::vkwfc
