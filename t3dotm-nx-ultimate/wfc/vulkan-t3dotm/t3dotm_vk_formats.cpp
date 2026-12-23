#include "t3dotm_vk_formats.h"

#include <algorithm>

#include <rex/graphics/xenos.h>

namespace t3dotm::vk {

VkFormat T3dotmVkColorRenderTargetFormat(uint32_t formato) {
  using F = rex::graphics::xenos::ColorRenderTargetFormat;
  switch (F(formato)) {
    case F::k_8_8_8_8:
    case F::k_8_8_8_8_GAMMA:
      return VK_FORMAT_R8G8B8A8_UNORM;
    case F::k_2_10_10_10:
    case F::k_2_10_10_10_AS_10_10_10_10:
      return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case F::k_2_10_10_10_FLOAT:
    case F::k_2_10_10_10_FLOAT_AS_16_16_16_16:
    case F::k_16_16_16_16_FLOAT:
      return VK_FORMAT_R16G16B16A16_SFLOAT;
    case F::k_16_16_16_16:
      return VK_FORMAT_R16G16B16A16_SNORM;
    case F::k_16_16:
      return VK_FORMAT_R16G16_SNORM;
    case F::k_16_16_FLOAT:
      return VK_FORMAT_R16G16_SFLOAT;
    case F::k_32_FLOAT:
      return VK_FORMAT_R32_SFLOAT;
    case F::k_32_32_FLOAT:
      return VK_FORMAT_R32G32_SFLOAT;
    default:
      return VK_FORMAT_UNDEFINED;
  }
}

VkFormat T3dotmVkColorResolvedFormat(uint32_t formato) {
  using F = rex::graphics::xenos::ColorFormat;
  switch (F(formato)) {
    case F::k_8_8_8_8:
    case F::k_8_8_8_8_A:
    case F::k_8_8_8_8_AS_16_16_16_16:
      return VK_FORMAT_R8G8B8A8_UNORM;
    case F::k_2_10_10_10:
    case F::k_2_10_10_10_AS_16_16_16_16:
      return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case F::k_8:
      return VK_FORMAT_R8_UNORM;
    case F::k_8_8:
      return VK_FORMAT_R8G8_UNORM;
    case F::k_16:
      return VK_FORMAT_R16_UNORM;
    case F::k_16_16:
      return VK_FORMAT_R16G16_UNORM;
    case F::k_16_16_16_16:
      return VK_FORMAT_R16G16B16A16_UNORM;
    case F::k_16_FLOAT:
      return VK_FORMAT_R16_SFLOAT;
    case F::k_16_16_FLOAT:
      return VK_FORMAT_R16G16_SFLOAT;
    case F::k_16_16_16_16_FLOAT:
      return VK_FORMAT_R16G16B16A16_SFLOAT;
    case F::k_32_FLOAT:
      return VK_FORMAT_R32_SFLOAT;
    case F::k_32_32_FLOAT:
      return VK_FORMAT_R32G32_SFLOAT;
    case F::k_32_32_32_32_FLOAT:
      return VK_FORMAT_R32G32B32A32_SFLOAT;
    default:
      return VK_FORMAT_UNDEFINED;
  }
}

uint64_t T3dotmVkTargetKey(uint32_t base, uint32_t format, uint32_t pitch) {
  return (uint64_t(base) << 20) | (uint64_t(format) << 16) | uint64_t(pitch);
}

uint32_t T3dotmVkTargetHeight(uint32_t pitch) {
  return std::min(kT3dotmVkMaxRenderTargetHeight, std::max<uint32_t>(720, (pitch + 15) & ~15u));
}

}  // namespace t3dotm::vk
