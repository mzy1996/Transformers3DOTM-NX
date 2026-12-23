#include "t3dotm_vk_pipeline.h"

#include <cstring>
#include <string>
#include <utility>

#include <rex/logging.h>
#include <rex/ui/vulkan/device.h>
#include <rex/x360/shader_entry.h>

#include "t3dotm_vk_descriptor_layout.h"
#include "t3dotm_vk_shader_modules.h"

namespace t3dotm::vk {
namespace {

bool SameDesc(const T3dotmVkPipelineDesc& a, const T3dotmVkPipelineDesc& b) {
  // Both are zero-initialized aggregate objects; compare the scalar/array fields explicitly to
  // avoid relying on padding bytes.
  if (a.vs != b.vs || a.ps != b.ps || a.ps_spec != b.ps_spec || a.topology != b.topology ||
      a.primitive_restart != b.primitive_restart || a.color_format != b.color_format ||
      a.depth_format != b.depth_format || a.depth_test != b.depth_test ||
      a.depth_write != b.depth_write || a.depth_compare != b.depth_compare ||
      a.stencil_test != b.stencil_test || a.front_stencil_fail != b.front_stencil_fail ||
      a.front_stencil_pass != b.front_stencil_pass ||
      a.front_stencil_depth_fail != b.front_stencil_depth_fail ||
      a.front_stencil_compare != b.front_stencil_compare ||
      a.front_stencil_compare_mask != b.front_stencil_compare_mask ||
      a.front_stencil_write_mask != b.front_stencil_write_mask ||
      a.front_stencil_reference != b.front_stencil_reference ||
      a.back_stencil_fail != b.back_stencil_fail ||
      a.back_stencil_pass != b.back_stencil_pass ||
      a.back_stencil_depth_fail != b.back_stencil_depth_fail ||
      a.back_stencil_compare != b.back_stencil_compare ||
      a.back_stencil_compare_mask != b.back_stencil_compare_mask ||
      a.back_stencil_write_mask != b.back_stencil_write_mask ||
      a.back_stencil_reference != b.back_stencil_reference ||
      a.depth_bias_enable != b.depth_bias_enable || a.depth_bias_constant != b.depth_bias_constant ||
      a.depth_bias_slope != b.depth_bias_slope || a.cull_mode != b.cull_mode ||
      a.front_face != b.front_face || a.blend_enable != b.blend_enable ||
      a.src_color != b.src_color || a.dst_color != b.dst_color || a.color_op != b.color_op ||
      a.src_alpha != b.src_alpha || a.dst_alpha != b.dst_alpha || a.alpha_op != b.alpha_op ||
      a.write_mask != b.write_mask) {
    return false;
  }
  if (a.vertex_input.attribute_count != b.vertex_input.attribute_count ||
      a.vertex_input.binding_count != b.vertex_input.binding_count ||
      a.vertex_input.specialization != b.vertex_input.specialization ||
      a.vertex_input.written_mask != b.vertex_input.written_mask ||
      a.vertex_input.valid != b.vertex_input.valid) {
    return false;
  }
  return std::memcmp(a.vertex_input.attributes.data(), b.vertex_input.attributes.data(),
                     sizeof(a.vertex_input.attributes)) == 0 &&
         std::memcmp(a.vertex_input.bindings.data(), b.vertex_input.bindings.data(),
                     sizeof(a.vertex_input.bindings)) == 0 &&
         std::memcmp(a.vertex_input.remap.data(), b.vertex_input.remap.data(),
                     sizeof(a.vertex_input.remap)) == 0;
}

bool HasStencil(VkFormat format) {
  return format == VK_FORMAT_D16_UNORM_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT ||
         format == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

}  // namespace

bool T3dotmVkPipelineCache::Initialize(const rex::ui::vulkan::VulkanDevice* device,
                                    const T3dotmVkDescriptorLayouts* layouts,
                                    T3dotmVkShaderModuleCache* modules) {
  if (!device || !layouts || !layouts->pipeline_layout || !modules) return false;
  device_ = device;
  layouts_ = layouts;
  modules_ = modules;
  entries_.reserve(64);
  return true;
}

void T3dotmVkPipelineCache::Shutdown() {
  if (!device_) return;
  for (const Entry& entry : entries_) {
    if (entry.pipeline != VK_NULL_HANDLE) {
      device_->functions().vkDestroyPipeline(device_->device(), entry.pipeline, nullptr);
    }
  }
  entries_.clear();
  device_ = nullptr;
  layouts_ = nullptr;
  modules_ = nullptr;
  created_count_ = 0;
}

VkPipeline T3dotmVkPipelineCache::GetOrCreate(const T3dotmVkPipelineDesc& desc, std::string& error) {
  error.clear();
  if (!device_ || !layouts_ || !modules_) {
    error = "T3dotmVkPipelineCache: not initialized";
    return VK_NULL_HANDLE;
  }
  for (const Entry& entry : entries_) {
    if (SameDesc(entry.desc, desc)) return entry.pipeline;
  }
  if (!desc.vs) {
    error = "T3dotmVkPipelineCache: null vertex shader";
    return VK_NULL_HANDLE;
  }
  VkShaderModule vs_module = modules_->Get(*desc.vs);
  VkShaderModule ps_module = desc.ps ? modules_->Get(*desc.ps) : VK_NULL_HANDLE;
  if (!vs_module || (desc.ps && !ps_module)) {
    error = "T3dotmVkPipelineCache: shader module creation failed";
    return VK_NULL_HANDLE;
  }

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vs_module;
  stages[0].pName = "main";
  uint32_t stage_count = 1;
  T3dotmVkSpecConstant spec(desc.ps_spec);
  if (desc.ps) {
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = ps_module;
    stages[1].pName = "main";
    stages[1].pSpecializationInfo = &spec.info;
    stage_count = 2;
  }

  VkVertexInputBindingDescription bindings[16]{};
  VkVertexInputAttributeDescription attributes[16]{};
  for (uint32_t b = 0; b < desc.vertex_input.binding_count && b < 16; ++b) {
    bindings[b].binding = b;
    bindings[b].stride = desc.vertex_input.bindings[b].stride;
    bindings[b].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
  }
  uint32_t attribute_count = 0;
  for (uint32_t location = 0; location < 16; ++location) {
    const auto& a = desc.vertex_input.attributes[location];
    if (!a.present) continue;
    attributes[attribute_count].location = location;
    attributes[attribute_count].binding = a.binding;
    attributes[attribute_count].format = a.format;
    attributes[attribute_count].offset = a.offset;
    ++attribute_count;
  }
  VkPipelineVertexInputStateCreateInfo vertex_input{
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  vertex_input.vertexBindingDescriptionCount = desc.vertex_input.binding_count;
  vertex_input.pVertexBindingDescriptions = bindings;
  vertex_input.vertexAttributeDescriptionCount = attribute_count;
  vertex_input.pVertexAttributeDescriptions = attributes;

  VkPipelineInputAssemblyStateCreateInfo input_assembly{
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  input_assembly.topology = desc.topology;
  input_assembly.primitiveRestartEnable = desc.primitive_restart;

  VkViewport dummy_viewport{0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
  VkRect2D dummy_scissor{{0, 0}, {1, 1}};
  VkPipelineViewportStateCreateInfo viewport_state{
      VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport_state.viewportCount = 1;
  viewport_state.pViewports = &dummy_viewport;
  viewport_state.scissorCount = 1;
  viewport_state.pScissors = &dummy_scissor;

  VkPipelineRasterizationStateCreateInfo rasterizer{
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
  rasterizer.cullMode = desc.cull_mode;
  rasterizer.frontFace = desc.front_face;
  rasterizer.depthBiasEnable = desc.depth_bias_enable;
  rasterizer.depthBiasConstantFactor = desc.depth_bias_constant;
  rasterizer.depthBiasSlopeFactor = desc.depth_bias_slope;
  rasterizer.lineWidth = 1.0f;

  VkPipelineMultisampleStateCreateInfo multisample{
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

  VkPipelineDepthStencilStateCreateInfo depth_stencil{
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  if (desc.depth_format != VK_FORMAT_UNDEFINED) {
    depth_stencil.depthTestEnable = desc.depth_test;
    depth_stencil.depthWriteEnable = desc.depth_write;
    depth_stencil.depthCompareOp = desc.depth_compare;
    depth_stencil.depthBoundsTestEnable = VK_FALSE;
    depth_stencil.minDepthBounds = 0.0f;
    depth_stencil.maxDepthBounds = 1.0f;
    depth_stencil.stencilTestEnable = desc.stencil_test;
    depth_stencil.front.failOp = desc.front_stencil_fail;
    depth_stencil.front.passOp = desc.front_stencil_pass;
    depth_stencil.front.depthFailOp = desc.front_stencil_depth_fail;
    depth_stencil.front.compareOp = desc.front_stencil_compare;
    depth_stencil.front.compareMask = desc.front_stencil_compare_mask;
    depth_stencil.front.writeMask = desc.front_stencil_write_mask;
    depth_stencil.front.reference = desc.front_stencil_reference;
    depth_stencil.back.failOp = desc.back_stencil_fail;
    depth_stencil.back.passOp = desc.back_stencil_pass;
    depth_stencil.back.depthFailOp = desc.back_stencil_depth_fail;
    depth_stencil.back.compareOp = desc.back_stencil_compare;
    depth_stencil.back.compareMask = desc.back_stencil_compare_mask;
    depth_stencil.back.writeMask = desc.back_stencil_write_mask;
    depth_stencil.back.reference = desc.back_stencil_reference;
  }

  VkPipelineColorBlendAttachmentState blend_attachment{};
  blend_attachment.colorWriteMask = desc.write_mask;
  blend_attachment.blendEnable = desc.blend_enable;
  blend_attachment.srcColorBlendFactor = desc.src_color;
  blend_attachment.dstColorBlendFactor = desc.dst_color;
  blend_attachment.colorBlendOp = desc.color_op;
  blend_attachment.srcAlphaBlendFactor = desc.src_alpha;
  blend_attachment.dstAlphaBlendFactor = desc.dst_alpha;
  blend_attachment.alphaBlendOp = desc.alpha_op;
  VkPipelineColorBlendStateCreateInfo color_blend{
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  if (desc.color_format != VK_FORMAT_UNDEFINED) {
    color_blend.attachmentCount = 1;
    color_blend.pAttachments = &blend_attachment;
  }

  const VkDynamicState dynamic_states[3] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                           VK_DYNAMIC_STATE_BLEND_CONSTANTS};
  VkPipelineDynamicStateCreateInfo dynamic_state{
      VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic_state.dynamicStateCount = 3;
  dynamic_state.pDynamicStates = dynamic_states;

  VkPipelineRenderingCreateInfo rendering_info{
      VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  rendering_info.colorAttachmentCount = desc.color_format != VK_FORMAT_UNDEFINED ? 1 : 0;
  rendering_info.pColorAttachmentFormats = &desc.color_format;
  rendering_info.depthAttachmentFormat = desc.depth_format;
  rendering_info.stencilAttachmentFormat =
      HasStencil(desc.depth_format) ? desc.depth_format : VK_FORMAT_UNDEFINED;

  VkGraphicsPipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  pipeline_info.pNext = &rendering_info;
  pipeline_info.stageCount = stage_count;
  pipeline_info.pStages = stages;
  pipeline_info.pVertexInputState = &vertex_input;
  pipeline_info.pInputAssemblyState = &input_assembly;
  pipeline_info.pViewportState = &viewport_state;
  pipeline_info.pRasterizationState = &rasterizer;
  pipeline_info.pMultisampleState = &multisample;
  pipeline_info.pDepthStencilState = &depth_stencil;
  pipeline_info.pColorBlendState = &color_blend;
  pipeline_info.pDynamicState = &dynamic_state;
  pipeline_info.layout = layouts_->pipeline_layout;
  pipeline_info.renderPass = VK_NULL_HANDLE;

  VkPipeline pipeline = VK_NULL_HANDLE;
  const VkResult vr = device_->functions().vkCreateGraphicsPipelines(
      device_->device(), VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
  if (vr != VK_SUCCESS) {
    error = "vkCreateGraphicsPipelines failed (VkResult " + std::to_string(int(vr)) + ")";
    REXLOG_ERROR("[t3dotm_vk] {} (VS {:016X}, PS {:016X}, color fmt {}, depth fmt {})", error,
                 desc.vs->huella, desc.ps ? desc.ps->huella : uint64_t(0), uint32_t(desc.color_format),
                 uint32_t(desc.depth_format));
    return VK_NULL_HANDLE;
  }
  Entry entry;
  entry.desc = desc;
  entry.pipeline = pipeline;
  entries_.push_back(entry);
  ++created_count_;
  return pipeline;
}

}  // namespace t3dotm::vk
