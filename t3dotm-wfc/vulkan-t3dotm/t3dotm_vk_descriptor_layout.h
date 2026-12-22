// Shared descriptor/pipeline layout for the T3DOTM SPIR-V shader pack.
// Reflection of the 251 shaders (SHADER_PACK_REFLECTION.md): only sets 0, 1 and 4 are used,
// bindings 0..11, UBOs at set 4 bindings 0..2, and SpecId 0 (g_SpecConstants) in every pixel shader.
#pragma once

#include <cstdint>
#include <string>

#include <rex/ui/vulkan/api.h>

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vk {

constexpr uint32_t kMaxTextureBindings = 12;
constexpr uint32_t kUniformBufferBindings = 3;

struct T3dotmVkDescriptorLayouts {
  VkDescriptorSetLayout textures = VK_NULL_HANDLE;  // set 0: sampled images 0..11
  VkDescriptorSetLayout samplers = VK_NULL_HANDLE;  // set 1: samplers 0..11
  // set 2: one static uniform buffer at binding 0. DXC put HLSL's global g_ManualesR0 in an
  // implicit $Globals cbuffer at set 0 binding 0 (same slot as a pixel texture!). LoadShaderPack
  // relocates those $Globals variables to set 2 binding 0 so the pipeline layout has one
  // descriptor type per slot. The buffer holds uint32 g_ManualesR0 = 2 at offset 0.
  VkDescriptorSetLayout globals = VK_NULL_HANDLE;
  VkDescriptorSetLayout empty_set3 = VK_NULL_HANDLE;
  VkDescriptorSetLayout uniforms = VK_NULL_HANDLE;  // set 4: dynamic uniform buffers 0..2
  VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;

  bool Create(const rex::ui::vulkan::VulkanDevice* device, std::string& error);
  void Destroy(const rex::ui::vulkan::VulkanDevice* device);
};

struct T3dotmVkSpecConstant {
  uint32_t value = 0;
  VkSpecializationMapEntry entry{};
  VkSpecializationInfo info{};

  T3dotmVkSpecConstant();
  explicit T3dotmVkSpecConstant(uint32_t spec_constants);
};

}  // namespace t3dotm::vk
