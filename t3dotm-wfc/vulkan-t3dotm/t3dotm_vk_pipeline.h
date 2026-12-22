// VulkanT3dotm graphics-pipeline cache. T3DOTM SPIR-V modules + our descriptor-set layout are combined
// into dynamic-rendering VkPipelines. Viewport and scissor are dynamic states; the pipeline key
// holds the actual T3DOTM draw state (shaders/spec/vertex input/topology/color+depth formats/blend/
// depth/cull/write mask) so later Dibujar changes only translate guest registers to this struct.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <rex/ui/vulkan/api.h>

#include "t3dotm_vk_vertex_input.h"

namespace rex::ui::vulkan {
class VulkanDevice;
}
namespace rex::x360 {
struct EntradaShader;
}
namespace t3dotm::vk {
class T3dotmVkDescriptorLayouts;
class T3dotmVkShaderModuleCache;
}  // namespace t3dotm::vk

namespace t3dotm::vk {

struct T3dotmVkPipelineDesc {
  const rex::x360::EntradaShader* vs = nullptr;
  const rex::x360::EntradaShader* ps = nullptr;
  T3dotmVkVertexInput vertex_input{};
  uint32_t ps_spec = 0;

  VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkBool32 primitive_restart = VK_FALSE;

  VkFormat color_format = VK_FORMAT_UNDEFINED;
  VkFormat depth_format = VK_FORMAT_UNDEFINED;

  VkBool32 depth_test = VK_FALSE;
  VkBool32 depth_write = VK_FALSE;
  VkCompareOp depth_compare = VK_COMPARE_OP_ALWAYS;
  VkBool32 stencil_test = VK_FALSE;
  VkStencilOp front_stencil_fail = VK_STENCIL_OP_KEEP;
  VkStencilOp front_stencil_pass = VK_STENCIL_OP_KEEP;
  VkStencilOp front_stencil_depth_fail = VK_STENCIL_OP_KEEP;
  VkCompareOp front_stencil_compare = VK_COMPARE_OP_ALWAYS;
  uint32_t front_stencil_compare_mask = 0xFF;
  uint32_t front_stencil_write_mask = 0xFF;
  uint32_t front_stencil_reference = 0;
  VkStencilOp back_stencil_fail = VK_STENCIL_OP_KEEP;
  VkStencilOp back_stencil_pass = VK_STENCIL_OP_KEEP;
  VkStencilOp back_stencil_depth_fail = VK_STENCIL_OP_KEEP;
  VkCompareOp back_stencil_compare = VK_COMPARE_OP_ALWAYS;
  uint32_t back_stencil_compare_mask = 0xFF;
  uint32_t back_stencil_write_mask = 0xFF;
  uint32_t back_stencil_reference = 0;
  VkBool32 depth_bias_enable = VK_FALSE;
  float depth_bias_constant = 0.0f;
  float depth_bias_slope = 0.0f;

  VkCullModeFlags cull_mode = VK_CULL_MODE_NONE;
  VkFrontFace front_face = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  VkBool32 blend_enable = VK_FALSE;
  VkBlendFactor src_color = VK_BLEND_FACTOR_ONE;
  VkBlendFactor dst_color = VK_BLEND_FACTOR_ZERO;
  VkBlendOp color_op = VK_BLEND_OP_ADD;
  VkBlendFactor src_alpha = VK_BLEND_FACTOR_ONE;
  VkBlendFactor dst_alpha = VK_BLEND_FACTOR_ZERO;
  VkBlendOp alpha_op = VK_BLEND_OP_ADD;
  VkColorComponentFlags write_mask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
};

class T3dotmVkPipelineCache {
 public:
  T3dotmVkPipelineCache() = default;
  T3dotmVkPipelineCache(const T3dotmVkPipelineCache&) = delete;
  T3dotmVkPipelineCache& operator=(const T3dotmVkPipelineCache&) = delete;

  bool Initialize(const rex::ui::vulkan::VulkanDevice* device,
                  const T3dotmVkDescriptorLayouts* layouts, T3dotmVkShaderModuleCache* modules);
  void Shutdown();
  bool initialized() const { return device_ != nullptr; }

  // Returns a cached or newly built dynamic-rendering pipeline, or VK_NULL_HANDLE with error set.
  VkPipeline GetOrCreate(const T3dotmVkPipelineDesc& desc, std::string& error);
  size_t size() const { return entries_.size(); }
  uint64_t created_count() const { return created_count_; }

 private:
  struct Entry {
    T3dotmVkPipelineDesc desc{};
    VkPipeline pipeline = VK_NULL_HANDLE;
  };
  const rex::ui::vulkan::VulkanDevice* device_ = nullptr;
  const T3dotmVkDescriptorLayouts* layouts_ = nullptr;
  T3dotmVkShaderModuleCache* modules_ = nullptr;
  std::vector<Entry> entries_;
  uint64_t created_count_ = 0;
};

}  // namespace t3dotm::vk
