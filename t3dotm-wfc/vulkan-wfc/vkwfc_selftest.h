#pragma once

#include <filesystem>
#include <string>

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vkwfc {

// P1 VulkanWfc smoke test: records a real Vulkan command buffer on the live NVK device, renders a
// full-screen triangle using DXC-compiled SPIR-V into a 64x64 RGBA8 render target and reads the
// center pixel back. Uses the WFC Vulkan descriptor/pipeline-layout helper. Does not depend on the
// old Xenia VulkanCommandProcessor's draw path.
bool RunVulkanSmokeTest(const rex::ui::vulkan::VulkanDevice* device, std::string& report);

// P1.5: load the real t3dotm-shaders.bin via the new C++ loader and create a VkShaderModule for
// every one of its 251 SPIR-V modules on the live NVK device (destroying them immediately).
bool RunWfcShaderPackProbe(const rex::ui::vulkan::VulkanDevice* device,
                           const std::filesystem::path& pack_path, std::string& report);

// P2 start: create a real VkGraphicsPipeline for the WFC final-composition pair
// (VS 91EEC5FA665F89DA / PS EFD0F9A0A37C7C7B from the v95 log) with the new descriptor layout.
// This compiles/links the real WFC SPIR-V through NVK; it does not draw yet.
bool RunWfcPipelineProbe(const rex::ui::vulkan::VulkanDevice* device,
                         const std::filesystem::path& pack_path, std::string& report);

// Submits an empty command buffer + fence on the graphics queue and waits for it. Called after each
// VulkanWfc probe so a delayed NVK channel loss is attributed to the probe that caused it.
bool CheckVulkanQueueAlive(const rex::ui::vulkan::VulkanDevice* device, std::string& report);

}  // namespace t3dotm::vkwfc
