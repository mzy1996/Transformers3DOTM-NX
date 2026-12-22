#include "t3dotm_vk_resolve_copy.h"

#include <array>
#include <cstdint>
#include <cstring>

#include <rex/logging.h>
#include <rex/ui/vulkan/device.h>

#include "t3dotm_vk_commands.h"
#include "t3dotm_vk_resolve_shaders.h"
#include "t3dotm_vk_rt_ops.h"

namespace t3dotm::vk {

bool T3dotmVkResolveCopy::Initialize(const rex::ui::vulkan::VulkanDevice* device,
                                  std::string& error) {
  if (device_ != nullptr) return true;
  if (!device || device->device() == VK_NULL_HANDLE) {
    error = "T3dotmVkResolveCopy: null VulkanDevice";
    return false;
  }
  device_ = device;
  const auto& fn = device_->functions();
  VkShaderModuleCreateInfo smi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  smi.codeSize = sizeof(kResolveCopyVertSpirv);
  smi.pCode = kResolveCopyVertSpirv;
  if (fn.vkCreateShaderModule(device_->device(), &smi, nullptr, &vertex_shader_) != VK_SUCCESS) {
    error = "T3dotmVkResolveCopy: vkCreateShaderModule(vertex)";
    Shutdown();
    return false;
  }
  smi.codeSize = sizeof(kResolveCopyFragSpirv);
  smi.pCode = kResolveCopyFragSpirv;
  if (fn.vkCreateShaderModule(device_->device(), &smi, nullptr, &fragment_shader_) != VK_SUCCESS) {
    error = "T3dotmVkResolveCopy: vkCreateShaderModule(fragment)";
    Shutdown();
    return false;
  }
  VkDescriptorSetLayoutBinding binding{};
  binding.binding = 0;
  binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  binding.descriptorCount = 1;
  binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  VkDescriptorSetLayoutCreateInfo dli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  dli.bindingCount = 1;
  dli.pBindings = &binding;
  if (fn.vkCreateDescriptorSetLayout(device_->device(), &dli, nullptr, &descriptor_layout_) !=
      VK_SUCCESS) {
    error = "T3dotmVkResolveCopy: vkCreateDescriptorSetLayout";
    Shutdown();
    return false;
  }
  VkPushConstantRange push_range{};
  push_range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  push_range.offset = 0;
  push_range.size = 32;  // ivec2 offset, ivec2 source_size, float scale, float padding[3]
  VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pli.setLayoutCount = 1;
  pli.pSetLayouts = &descriptor_layout_;
  pli.pushConstantRangeCount = 1;
  pli.pPushConstantRanges = &push_range;
  if (fn.vkCreatePipelineLayout(device_->device(), &pli, nullptr, &pipeline_layout_) != VK_SUCCESS) {
    error = "T3dotmVkResolveCopy: vkCreatePipelineLayout";
    Shutdown();
    return false;
  }
  VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler_info.magFilter = VK_FILTER_NEAREST;
  sampler_info.minFilter = VK_FILTER_NEAREST;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.maxLod = 0.0f;
  if (fn.vkCreateSampler(device_->device(), &sampler_info, nullptr, &sampler_) != VK_SUCCESS) {
    error = "T3dotmVkResolveCopy: vkCreateSampler";
    Shutdown();
    return false;
  }
  return true;
}

void T3dotmVkResolveCopy::Shutdown() {
  if (!device_) return;
  const auto& fn = device_->functions();
  const VkDevice dev = device_->device();
  for (auto& pair : pipelines_) fn.vkDestroyPipeline(dev, pair.second, nullptr);
  pipelines_.clear();
  if (sampler_) fn.vkDestroySampler(dev, sampler_, nullptr);
  sampler_ = VK_NULL_HANDLE;
  if (pipeline_layout_) fn.vkDestroyPipelineLayout(dev, pipeline_layout_, nullptr);
  pipeline_layout_ = VK_NULL_HANDLE;
  if (descriptor_layout_) fn.vkDestroyDescriptorSetLayout(dev, descriptor_layout_, nullptr);
  descriptor_layout_ = VK_NULL_HANDLE;
  if (fragment_shader_) fn.vkDestroyShaderModule(dev, fragment_shader_, nullptr);
  fragment_shader_ = VK_NULL_HANDLE;
  if (vertex_shader_) fn.vkDestroyShaderModule(dev, vertex_shader_, nullptr);
  vertex_shader_ = VK_NULL_HANDLE;
  device_ = nullptr;
}

VkPipeline T3dotmVkResolveCopy::GetPipeline(VkFormat format, std::string& error) {
  auto found = pipelines_.find(format);
  if (found != pipelines_.end()) return found->second;
  const auto& fn = device_->functions();
  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vertex_shader_;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = fragment_shader_;
  stages[1].pName = "main";
  VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  vp.viewportCount = 1;
  vp.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rs.polygonMode = VK_POLYGON_MODE_FILL;
  rs.cullMode = VK_CULL_MODE_NONE;
  rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  rs.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState attach{};
  attach.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  cb.attachmentCount = 1;
  cb.pAttachments = &attach;
  constexpr VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = 2;
  dynamic.pDynamicStates = dynamic_states;
  VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachmentFormats = &format;
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.pNext = &rendering;
  info.stageCount = 2;
  info.pStages = stages;
  info.pVertexInputState = &vi;
  info.pInputAssemblyState = &ia;
  info.pViewportState = &vp;
  info.pRasterizationState = &rs;
  info.pMultisampleState = &ms;
  info.pColorBlendState = &cb;
  info.pDynamicState = &dynamic;
  info.layout = pipeline_layout_;
  VkPipeline pipeline = VK_NULL_HANDLE;
  const VkResult vr = fn.vkCreateGraphicsPipelines(device_->device(), VK_NULL_HANDLE, 1, &info,
                                                   nullptr, &pipeline);
  if (vr != VK_SUCCESS) {
    error = "T3dotmVkResolveCopy: vkCreateGraphicsPipelines (VkResult " + std::to_string(int(vr)) + ")";
    return VK_NULL_HANDLE;
  }
  pipelines_.emplace(format, pipeline);
  return pipeline;
}

bool T3dotmVkResolveCopy::Record(T3dotmVkImage& source, uint32_t x0, uint32_t y0, uint32_t width,
                              uint32_t height, T3dotmVkImage& destination, uint32_t dx, uint32_t dy,
                              float scale, T3dotmVkCommandRecorder* commands,
                              VkDescriptorSet descriptor_set, std::string& error) {
  if (!device_ || !commands || !descriptor_set || !width || !height) return false;
  VkPipeline pipeline = GetPipeline(destination.format, error);
  if (!pipeline) return false;
  if (!commands->Begin(error)) return false;
  const auto& fn = device_->functions();
  VkCommandBuffer cmd = commands->command_buffer();

  VkDescriptorImageInfo image_info{sampler_, source.view,
                                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstSet = descriptor_set;
  write.dstBinding = 0;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &image_info;
  fn.vkUpdateDescriptorSets(device_->device(), 1, &write, 0, nullptr);

  T3dotmVkCmdTransitionImage(device_, cmd, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  T3dotmVkCmdTransitionImage(device_, cmd, destination, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  attachment.imageView = destination.view;
  attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering.renderArea = {{0, 0}, {destination.extent.width, destination.extent.height}};
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachments = &attachment;
  fn.vkCmdBeginRendering(cmd, &rendering);
  VkViewport viewport{float(dx), float(dy), float(width), float(height), 0.0f, 1.0f};
  VkRect2D scissor{{int32_t(dx), int32_t(dy)}, {width, height}};
  fn.vkCmdSetViewport(cmd, 0, 1, &viewport);
  fn.vkCmdSetScissor(cmd, 0, 1, &scissor);

  struct PushParams {
    int32_t offset[2];
    int32_t source_size[2];
    float scale;
    float padding[3];
  } params{};
  static_assert(sizeof(PushParams) == 32);
  params.offset[0] = int32_t(x0) - int32_t(dx);
  params.offset[1] = int32_t(y0) - int32_t(dy);
  params.source_size[0] = int32_t(width);
  params.source_size[1] = int32_t(height);
  params.scale = scale;
  fn.vkCmdPushConstants(cmd, pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                        sizeof(params), &params);
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1,
                             &descriptor_set, 0, nullptr);
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  fn.vkCmdEndRendering(cmd);
  return true;
}

}  // namespace t3dotm::vk
