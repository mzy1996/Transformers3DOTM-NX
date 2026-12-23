#include "t3dotm_vk_descriptor_layout.h"

#include <array>

#include <rex/ui/vulkan/device.h>

namespace t3dotm::vk {
namespace {

bool CreateSimpleLayout(const rex::ui::vulkan::VulkanDevice* device,
                        const VkDescriptorSetLayoutBinding* bindings,
                        uint32_t binding_count, VkDescriptorSetLayout& out, std::string& error,
                        const char* name) {
  VkDescriptorSetLayoutCreateInfo create_info{};
  create_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  create_info.bindingCount = binding_count;
  create_info.pBindings = bindings;
  const VkResult result =
      device->functions().vkCreateDescriptorSetLayout(device->device(), &create_info, nullptr, &out);
  if (result != VK_SUCCESS) {
    error = std::string("vkCreateDescriptorSetLayout failed for ") + name + " (" +
            std::to_string(static_cast<int>(result)) + ")";
    return false;
  }
  return true;
}

}  // namespace

bool T3dotmVkDescriptorLayouts::Create(const rex::ui::vulkan::VulkanDevice* device,
                                    std::string& error) {
  error.clear();
  if (!device || device->device() == VK_NULL_HANDLE) {
    error = "null VkDevice";
    return false;
  }

  constexpr VkShaderStageFlags kStages =
      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

  // set 0: sampled images at bindings 0..11 (all referenced descriptor bindings in the pack).
  std::array<VkDescriptorSetLayoutBinding, kMaxTextureBindings> texture_bindings{};
  for (uint32_t i = 0; i < kMaxTextureBindings; ++i) {
    texture_bindings[i].binding = i;
    texture_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    texture_bindings[i].descriptorCount = 1;
    texture_bindings[i].stageFlags = kStages;
  }
  if (!CreateSimpleLayout(device, texture_bindings.data(), kMaxTextureBindings, textures, error,
                          "textures(set 0)")) {
    Destroy(device);
    return false;
  }

  // set 1: separate samplers at bindings 0..11 (T3DOTM HLSL uses vk::binding(n, 1)).
  std::array<VkDescriptorSetLayoutBinding, kMaxTextureBindings> sampler_bindings{};
  for (uint32_t i = 0; i < kMaxTextureBindings; ++i) {
    sampler_bindings[i].binding = i;
    sampler_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    sampler_bindings[i].descriptorCount = 1;
    sampler_bindings[i].stageFlags = kStages;
  }
  if (!CreateSimpleLayout(device, sampler_bindings.data(), kMaxTextureBindings, samplers, error,
                          "samplers(set 1)")) {
    Destroy(device);
    return false;
  }

  // set 2: the relocated $Globals block of the 41 vertex shaders that DXC puts there.
  VkDescriptorSetLayoutBinding globals_binding{};
  globals_binding.binding = 0;
  globals_binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
  globals_binding.descriptorCount = 1;
  globals_binding.stageFlags = kStages;
  if (!CreateSimpleLayout(device, &globals_binding, 1, globals, error, "globals(set 2)") ||
      !CreateSimpleLayout(device, nullptr, 0, empty_set3, error, "empty set 3")) {
    Destroy(device);
    return false;
  }

  // set 4: dynamic uniform buffers at bindings 0..2 (g_UboVertex, g_UboPixel, g_UboCompartidas).
  std::array<VkDescriptorSetLayoutBinding, kUniformBufferBindings> uniform_bindings{};
  for (uint32_t i = 0; i < kUniformBufferBindings; ++i) {
    uniform_bindings[i].binding = i;
    uniform_bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    uniform_bindings[i].descriptorCount = 1;
    uniform_bindings[i].stageFlags = kStages;
  }
  if (!CreateSimpleLayout(device, uniform_bindings.data(), kUniformBufferBindings, uniforms, error,
                          "uniforms(set 4)")) {
    Destroy(device);
    return false;
  }

  const std::array<VkDescriptorSetLayout, 5> set_layouts{
      textures, samplers, globals, empty_set3, uniforms};
  VkPipelineLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layout_info.setLayoutCount = static_cast<uint32_t>(set_layouts.size());
  layout_info.pSetLayouts = set_layouts.data();
  const VkResult result = device->functions().vkCreatePipelineLayout(device->device(), &layout_info,
                                                                      nullptr, &pipeline_layout);
  if (result != VK_SUCCESS) {
    error = "vkCreatePipelineLayout failed (" + std::to_string(static_cast<int>(result)) + ")";
    pipeline_layout = VK_NULL_HANDLE;
    Destroy(device);
    return false;
  }
  return true;
}

void T3dotmVkDescriptorLayouts::Destroy(const rex::ui::vulkan::VulkanDevice* device) {
  if (!device || device->device() == VK_NULL_HANDLE) return;
  if (pipeline_layout != VK_NULL_HANDLE) {
    device->functions().vkDestroyPipelineLayout(device->device(), pipeline_layout, nullptr);
    pipeline_layout = VK_NULL_HANDLE;
  }
  for (VkDescriptorSetLayout* layout : {&textures, &samplers, &globals, &empty_set3, &uniforms}) {
    if (*layout != VK_NULL_HANDLE) {
      device->functions().vkDestroyDescriptorSetLayout(device->device(), *layout, nullptr);
      *layout = VK_NULL_HANDLE;
    }
  }
}

T3dotmVkSpecConstant::T3dotmVkSpecConstant() {
  entry.constantID = 0;  // SpecId 0 = g_SpecConstants in all 145 T3DOTM pixel shaders
  entry.offset = 0;
  entry.size = sizeof(uint32_t);
  info.mapEntryCount = 1;
  info.pMapEntries = &entry;
  info.dataSize = sizeof(uint32_t);
  info.pData = &value;
}

T3dotmVkSpecConstant::T3dotmVkSpecConstant(uint32_t spec_constants) : T3dotmVkSpecConstant() {
  value = spec_constants;
}

}  // namespace t3dotm::vk
