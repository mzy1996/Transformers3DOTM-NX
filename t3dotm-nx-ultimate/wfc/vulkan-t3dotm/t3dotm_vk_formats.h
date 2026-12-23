// Guest Xenos color/depth format -> VkFormat mapping for the VulkanT3dotm render-target layer.
// Mirrors RenderDk's FormatoHostDestinoColor / FormatoHostResueltaColor and its D24S8 depth
// convention so the new backend accepts exactly the formats the deko3d path accepts.
#pragma once

#include <cstdint>

#include <rex/ui/vulkan/api.h>

namespace t3dotm::vk {

// Returns VK_FORMAT_UNDEFINED when the xenos format is not supported (callers reject the draw /
// resolve, as RenderDk does, instead of substituting a different format).
VkFormat T3dotmVkColorRenderTargetFormat(uint32_t xenos_color_render_target_format);
VkFormat T3dotmVkColorResolvedFormat(uint32_t xenos_color_format);

// RenderDk always uses D24S8 for both guest depth formats (24-bit fixed and float).
constexpr VkFormat T3dotmVkDepthRenderTargetFormat() { return VK_FORMAT_D24_UNORM_S8_UINT; }

constexpr uint32_t kT3dotmVkMaxRenderTargetHeight = 2048;

// Same key and height as RenderDk::DestinoColor/DestinoProfundidad:
// key = (base << 20) | (format << 16) | pitch;
// height = min(2048, max(720, align_up(pitch, 16))).
uint64_t T3dotmVkTargetKey(uint32_t base, uint32_t format, uint32_t pitch);
uint32_t T3dotmVkTargetHeight(uint32_t pitch);

}  // namespace t3dotm::vk
