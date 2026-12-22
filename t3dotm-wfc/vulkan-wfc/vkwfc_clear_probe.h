#pragma once

#include <string>

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vkwfc {
// Hardware probe for the new resource layer: target cache image -> full + rect dynamic-rendering
// clears -> staging readback. Only called from the T3DOTM_VULKAN_PROBES build.
bool RunVulkanWfcClearProbe(const rex::ui::vulkan::VulkanDevice* device, std::string& report);
}  // namespace t3dotm::vkwfc
