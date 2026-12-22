#pragma once

#include <string>

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vkwfc {

// P1.6: use WfcVkDescriptorLayouts for real descriptor-set allocation and binding. Renders a
// full-screen triangle whose PS samples a 2x2 texture (set 0 binding 0), a sampler (set 1 binding
// 0) and a dynamic UBO tint (set 4 binding 0, dynamic offset 256), then reads the 64x64 result back.
bool RunVulkanDescriptorBindingTest(const rex::ui::vulkan::VulkanDevice* device,
                                    std::string& report);

}  // namespace t3dotm::vkwfc
