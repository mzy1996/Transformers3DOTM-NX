#include "t3dotm_vk_descriptor_selftest.h"

#include <cstdint>
#include <cstring>
#include <string>

#include <rex/ui/vulkan/device.h>

#include "t3dotm_vk_descriptor_layout.h"
#include "t3dotm_vk_descriptor_test_shaders.h"

namespace t3dotm::vk {
namespace {

constexpr uint32_t kSize = 64;
constexpr VkDeviceSize kImageBytes = uint64_t(kSize) * kSize * 4;
constexpr VkDeviceSize kUboOffset = 256;

struct DescResources {
  const rex::ui::vulkan::VulkanDevice* vd = nullptr;
  T3dotmVkDescriptorLayouts layouts;
  VkRenderPass render_pass = VK_NULL_HANDLE;
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory image_memory = VK_NULL_HANDLE;
  VkImageView image_view = VK_NULL_HANDLE;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  VkImage texture = VK_NULL_HANDLE;
  VkDeviceMemory texture_memory = VK_NULL_HANDLE;
  VkImageView texture_view = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
  VkBuffer ubo = VK_NULL_HANDLE;
  VkDeviceMemory ubo_memory = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkShaderModule vs = VK_NULL_HANDLE;
  VkShaderModule ps = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkBuffer staging = VK_NULL_HANDLE;
  VkDeviceMemory staging_memory = VK_NULL_HANDLE;
  VkCommandPool cmd_pool = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;

  ~DescResources() {
    if (!vd) return;
    const auto& fn = vd->functions();
    VkDevice d = vd->device();
    if (fence) fn.vkDestroyFence(d, fence, nullptr);
    if (cmd_pool) fn.vkDestroyCommandPool(d, cmd_pool, nullptr);
    if (staging) fn.vkDestroyBuffer(d, staging, nullptr);
    if (staging_memory) fn.vkFreeMemory(d, staging_memory, nullptr);
    if (pipeline) fn.vkDestroyPipeline(d, pipeline, nullptr);
    if (ps) fn.vkDestroyShaderModule(d, ps, nullptr);
    if (vs) fn.vkDestroyShaderModule(d, vs, nullptr);
    if (pool) fn.vkDestroyDescriptorPool(d, pool, nullptr);
    if (ubo) fn.vkDestroyBuffer(d, ubo, nullptr);
    if (ubo_memory) fn.vkFreeMemory(d, ubo_memory, nullptr);
    if (sampler) fn.vkDestroySampler(d, sampler, nullptr);
    if (texture_view) fn.vkDestroyImageView(d, texture_view, nullptr);
    if (texture) fn.vkDestroyImage(d, texture, nullptr);
    if (texture_memory) fn.vkFreeMemory(d, texture_memory, nullptr);
    if (framebuffer) fn.vkDestroyFramebuffer(d, framebuffer, nullptr);
    if (image_view) fn.vkDestroyImageView(d, image_view, nullptr);
    if (image) fn.vkDestroyImage(d, image, nullptr);
    if (image_memory) fn.vkFreeMemory(d, image_memory, nullptr);
    if (render_pass) fn.vkDestroyRenderPass(d, render_pass, nullptr);
    layouts.Destroy(vd);
  }
};

std::string ErrorText(const char* step, VkResult result) {
  return std::string(step) + " (VkResult " + std::to_string(static_cast<int>(result)) + ")";
}

uint32_t FindMemoryType(const VkPhysicalDeviceMemoryProperties& props, uint32_t type_bits,
                        VkMemoryPropertyFlags wanted) {
  for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
    if ((type_bits & (1u << i)) &&
        (props.memoryTypes[i].propertyFlags & wanted) == wanted) {
      return i;
    }
  }
  return UINT32_MAX;
}

VkShaderModule CreateModule(const rex::ui::vulkan::VulkanDevice* vd, const uint32_t* words,
                            size_t count) {
  VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  info.codeSize = count * sizeof(uint32_t);
  info.pCode = words;
  VkShaderModule module = VK_NULL_HANDLE;
  if (vd->functions().vkCreateShaderModule(vd->device(), &info, nullptr, &module) != VK_SUCCESS) {
    return VK_NULL_HANDLE;
  }
  return module;
}

bool AllocateAndBind(const rex::ui::vulkan::VulkanDevice* vd, VkImage image,
                     VkDeviceMemory& memory, VkDeviceSize size, std::string& error) {
  VkPhysicalDeviceMemoryProperties props{};
  vd->vulkan_instance()->functions().vkGetPhysicalDeviceMemoryProperties(vd->physical_device(),
                                                                         &props);
  VkMemoryRequirements req{};
  vd->functions().vkGetImageMemoryRequirements(vd->device(), image, &req);
  const uint32_t type = FindMemoryType(props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (type == UINT32_MAX) {
    error = "no device-local memory type for image";
    return false;
  }
  VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  info.allocationSize = req.size;
  info.memoryTypeIndex = type;
  const VkResult r = vd->functions().vkAllocateMemory(vd->device(), &info, nullptr, &memory);
  if (r != VK_SUCCESS) {
    error = ErrorText("vkAllocateMemory(image)", r);
    return false;
  }
  vd->functions().vkBindImageMemory(vd->device(), image, memory, 0);
  (void)size;
  return true;
}

}  // namespace

bool RunVulkanDescriptorBindingTest(const rex::ui::vulkan::VulkanDevice* const vulkan_device,
                                    std::string& report) {
  report.clear();
  if (!vulkan_device || vulkan_device->device() == VK_NULL_HANDLE) {
    report = "null VulkanDevice";
    return false;
  }
  DescResources res;
  res.vd = vulkan_device;
  const auto& fn = vulkan_device->functions();
  const auto& ifn = vulkan_device->vulkan_instance()->functions();
  VkDevice d = vulkan_device->device();
  uint32_t family = vulkan_device->queue_family_graphics_compute();
  std::string error;
  if (!res.layouts.Create(vulkan_device, error)) {
    report = error;
    return false;
  }
  VkPhysicalDeviceMemoryProperties memory_props{};
  ifn.vkGetPhysicalDeviceMemoryProperties(vulkan_device->physical_device(), &memory_props);

  VkAttachmentDescription attachment{};
  attachment.format = VK_FORMAT_R8G8B8A8_UNORM;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &color_ref;
  VkSubpassDependency dependency{};
  dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
  dependency.dstSubpass = 0;
  dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  rpci.attachmentCount = 1;
  rpci.pAttachments = &attachment;
  rpci.subpassCount = 1;
  rpci.pSubpasses = &subpass;
  rpci.dependencyCount = 1;
  rpci.pDependencies = &dependency;
  VkResult vr = fn.vkCreateRenderPass(d, &rpci, nullptr, &res.render_pass);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateRenderPass", vr);
    return false;
  }

  // Output render target.
  VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image_info.imageType = VK_IMAGE_TYPE_2D;
  image_info.format = VK_FORMAT_R8G8B8A8_UNORM;
  image_info.extent = {kSize, kSize, 1};
  image_info.mipLevels = 1;
  image_info.arrayLayers = 1;
  image_info.samples = VK_SAMPLE_COUNT_1_BIT;
  image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
  image_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  vr = fn.vkCreateImage(d, &image_info, nullptr, &res.image);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateImage(output)", vr);
    return false;
  }
  if (!AllocateAndBind(vulkan_device, res.image, res.image_memory, 0, report)) return false;
  VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view_info.image = res.image;
  view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view_info.format = VK_FORMAT_R8G8B8A8_UNORM;
  view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  view_info.subresourceRange.levelCount = 1;
  view_info.subresourceRange.layerCount = 1;
  vr = fn.vkCreateImageView(d, &view_info, nullptr, &res.image_view);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateImageView(output)", vr);
    return false;
  }
  VkFramebufferCreateInfo fb_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  fb_info.renderPass = res.render_pass;
  fb_info.attachmentCount = 1;
  fb_info.pAttachments = &res.image_view;
  fb_info.width = kSize;
  fb_info.height = kSize;
  fb_info.layers = 1;
  vr = fn.vkCreateFramebuffer(d, &fb_info, nullptr, &res.framebuffer);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateFramebuffer", vr);
    return false;
  }

  // 2x2 sampled texture, cleared to (0.5, 1.0, 0.25, 1.0).
  VkImageCreateInfo texture_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  texture_info.imageType = VK_IMAGE_TYPE_2D;
  texture_info.format = VK_FORMAT_R8G8B8A8_UNORM;
  texture_info.extent = {2, 2, 1};
  texture_info.mipLevels = 1;
  texture_info.arrayLayers = 1;
  texture_info.samples = VK_SAMPLE_COUNT_1_BIT;
  texture_info.tiling = VK_IMAGE_TILING_OPTIMAL;
  texture_info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  texture_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  vr = fn.vkCreateImage(d, &texture_info, nullptr, &res.texture);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateImage(texture)", vr);
    return false;
  }
  if (!AllocateAndBind(vulkan_device, res.texture, res.texture_memory, 0, report)) return false;
  view_info.image = res.texture;
  vr = fn.vkCreateImageView(d, &view_info, nullptr, &res.texture_view);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateImageView(texture)", vr);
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
  vr = fn.vkCreateSampler(d, &sampler_info, nullptr, &res.sampler);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateSampler", vr);
    return false;
  }

  // 512-byte dynamic UBO; tint is written at offset 256 (dynamic offset used at bind).
  VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  buffer_info.size = 512;
  buffer_info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
  buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  vr = fn.vkCreateBuffer(d, &buffer_info, nullptr, &res.ubo);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateBuffer(ubo)", vr);
    return false;
  }
  VkMemoryRequirements ubo_req{};
  fn.vkGetBufferMemoryRequirements(d, res.ubo, &ubo_req);
  const uint32_t ubo_type = FindMemoryType(
      memory_props, ubo_req.memoryTypeBits,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (ubo_type == UINT32_MAX) {
    report = "no host-visible memory type for UBO";
    return false;
  }
  VkMemoryAllocateInfo alloc_info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc_info.allocationSize = ubo_req.size;
  alloc_info.memoryTypeIndex = ubo_type;
  vr = fn.vkAllocateMemory(d, &alloc_info, nullptr, &res.ubo_memory);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkAllocateMemory(ubo)", vr);
    return false;
  }
  fn.vkBindBufferMemory(d, res.ubo, res.ubo_memory, 0);
  void* ubo_map = nullptr;
  fn.vkMapMemory(d, res.ubo_memory, 0, 512, 0, &ubo_map);
  const float tint[4] = {1.0f, 0.5f, 1.0f, 1.0f};
  std::memcpy(static_cast<uint8_t*>(ubo_map) + kUboOffset, tint, sizeof(tint));
  fn.vkUnmapMemory(d, res.ubo_memory);

  // Descriptor pool/sets from the T3DOTM layouts.
  VkDescriptorPoolSize sizes[3]{
      {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kMaxTextureBindings},
      {VK_DESCRIPTOR_TYPE_SAMPLER, kMaxTextureBindings},
      {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kUniformBufferBindings}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 3;
  pool_info.poolSizeCount = 3;
  pool_info.pPoolSizes = sizes;
  vr = fn.vkCreateDescriptorPool(d, &pool_info, nullptr, &res.pool);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateDescriptorPool", vr);
    return false;
  }
  VkDescriptorSetLayout set_layouts[3]{res.layouts.textures, res.layouts.samplers,
                                      res.layouts.uniforms};
  VkDescriptorSet sets[3]{};
  VkDescriptorSetAllocateInfo set_alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  set_alloc.descriptorPool = res.pool;
  set_alloc.descriptorSetCount = 3;
  set_alloc.pSetLayouts = set_layouts;
  vr = fn.vkAllocateDescriptorSets(d, &set_alloc, sets);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkAllocateDescriptorSets", vr);
    return false;
  }
  VkDescriptorImageInfo image_desc{};
  image_desc.imageView = res.texture_view;
  image_desc.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  VkDescriptorImageInfo sampler_desc{};
  sampler_desc.sampler = res.sampler;
  VkDescriptorBufferInfo buffer_desc[3]{};
  for (VkDescriptorBufferInfo& info : buffer_desc) {
    info.buffer = res.ubo;
    info.offset = 0;
    info.range = 16;
  }
  VkWriteDescriptorSet writes[3]{};
  writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[0].dstSet = sets[0];
  writes[0].dstBinding = 0;
  writes[0].descriptorCount = 1;
  writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
  writes[0].pImageInfo = &image_desc;
  writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[1].dstSet = sets[1];
  writes[1].dstBinding = 0;
  writes[1].descriptorCount = 1;
  writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
  writes[1].pImageInfo = &sampler_desc;
  writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[2].dstSet = sets[2];
  writes[2].dstBinding = 0;
  writes[2].descriptorCount = 3;
  writes[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
  writes[2].pBufferInfo = buffer_desc;
  fn.vkUpdateDescriptorSets(d, 3, writes, 0, nullptr);

  res.vs = CreateModule(vulkan_device, kDescriptorTestVs,
                        sizeof(kDescriptorTestVs) / sizeof(kDescriptorTestVs[0]));
  res.ps = CreateModule(vulkan_device, kDescriptorTestPs,
                        sizeof(kDescriptorTestPs) / sizeof(kDescriptorTestPs[0]));
  if (!res.vs || !res.ps) {
    report = "vkCreateShaderModule failed for descriptor test SPIR-V";
    return false;
  }
  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = res.vs;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = res.ps;
  stages[1].pName = "main";
  VkPipelineVertexInputStateCreateInfo vertex_input{
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo input_assembly{
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkViewport viewport{0.0f, 0.0f, float(kSize), float(kSize), 0.0f, 1.0f};
  VkRect2D scissor{{0, 0}, {kSize, kSize}};
  VkPipelineViewportStateCreateInfo viewport_state{
      VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport_state.viewportCount = 1;
  viewport_state.pViewports = &viewport;
  viewport_state.scissorCount = 1;
  viewport_state.pScissors = &scissor;
  VkPipelineRasterizationStateCreateInfo rasterizer{
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
  rasterizer.cullMode = VK_CULL_MODE_NONE;
  rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  rasterizer.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo multisample{
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState blend_attachment{};
  blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo color_blend{
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  color_blend.attachmentCount = 1;
  color_blend.pAttachments = &blend_attachment;
  VkGraphicsPipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  pipeline_info.stageCount = 2;
  pipeline_info.pStages = stages;
  pipeline_info.pVertexInputState = &vertex_input;
  pipeline_info.pInputAssemblyState = &input_assembly;
  pipeline_info.pViewportState = &viewport_state;
  pipeline_info.pRasterizationState = &rasterizer;
  pipeline_info.pMultisampleState = &multisample;
  pipeline_info.pColorBlendState = &color_blend;
  pipeline_info.layout = res.layouts.pipeline_layout;
  pipeline_info.renderPass = res.render_pass;
  pipeline_info.subpass = 0;
  vr = fn.vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &res.pipeline);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateGraphicsPipelines(descriptor test)", vr);
    return false;
  }

  VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  cpci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  cpci.queueFamilyIndex = family;
  vr = fn.vkCreateCommandPool(d, &cpci, nullptr, &res.cmd_pool);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateCommandPool", vr);
    return false;
  }
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  VkCommandBufferAllocateInfo cmd_alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  cmd_alloc.commandPool = res.cmd_pool;
  cmd_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  cmd_alloc.commandBufferCount = 1;
  vr = fn.vkAllocateCommandBuffers(d, &cmd_alloc, &cmd);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkAllocateCommandBuffers", vr);
    return false;
  }
  VkBufferCreateInfo staging_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  staging_info.size = kImageBytes;
  staging_info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  staging_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  vr = fn.vkCreateBuffer(d, &staging_info, nullptr, &res.staging);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateBuffer(staging)", vr);
    return false;
  }
  VkMemoryRequirements staging_req{};
  fn.vkGetBufferMemoryRequirements(d, res.staging, &staging_req);
  const uint32_t staging_type = FindMemoryType(
      memory_props, staging_req.memoryTypeBits,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (staging_type == UINT32_MAX) {
    report = "no host-visible memory type for staging";
    return false;
  }
  alloc_info.allocationSize = staging_req.size;
  alloc_info.memoryTypeIndex = staging_type;
  vr = fn.vkAllocateMemory(d, &alloc_info, nullptr, &res.staging_memory);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkAllocateMemory(staging)", vr);
    return false;
  }
  fn.vkBindBufferMemory(d, res.staging, res.staging_memory, 0);

  VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  fn.vkBeginCommandBuffer(cmd, &begin_info);

  VkImageMemoryBarrier texture_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  texture_barrier.srcAccessMask = 0;
  texture_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  texture_barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  texture_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  texture_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  texture_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  texture_barrier.image = res.texture;
  texture_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  texture_barrier.subresourceRange.levelCount = 1;
  texture_barrier.subresourceRange.layerCount = 1;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          0, 0, nullptr, 0, nullptr, 1, &texture_barrier);
  VkClearColorValue texture_clear{};
  texture_clear.float32[0] = 0.5f;
  texture_clear.float32[1] = 1.0f;
  texture_clear.float32[2] = 0.25f;
  texture_clear.float32[3] = 1.0f;
  VkImageSubresourceRange texture_range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  fn.vkCmdClearColorImage(cmd, res.texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &texture_clear,
                          1, &texture_range);
  texture_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  texture_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  texture_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  texture_barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                          &texture_barrier);

  VkClearValue clear{};
  VkRenderPassBeginInfo pass_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  pass_begin.renderPass = res.render_pass;
  pass_begin.framebuffer = res.framebuffer;
  pass_begin.renderArea.extent = {kSize, kSize};
  pass_begin.clearValueCount = 1;
  pass_begin.pClearValues = &clear;
  fn.vkCmdBeginRenderPass(cmd, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, res.pipeline);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, res.layouts.pipeline_layout, 0,
                             1, &sets[0], 0, nullptr);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, res.layouts.pipeline_layout, 1,
                             1, &sets[1], 0, nullptr);
  const uint32_t dynamic_offsets[3]{static_cast<uint32_t>(kUboOffset),
                                     static_cast<uint32_t>(kUboOffset),
                                     static_cast<uint32_t>(kUboOffset)};
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, res.layouts.pipeline_layout, 4,
                             1, &sets[2], 3, dynamic_offsets);
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  fn.vkCmdEndRenderPass(cmd);

  VkImageMemoryBarrier output_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  output_barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  output_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  output_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  output_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  output_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  output_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  output_barrier.image = res.image;
  output_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  output_barrier.subresourceRange.levelCount = 1;
  output_barrier.subresourceRange.layerCount = 1;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                          &output_barrier);
  VkBufferImageCopy region{};
  region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  region.imageSubresource.layerCount = 1;
  region.imageExtent = {kSize, kSize, 1};
  fn.vkCmdCopyImageToBuffer(cmd, res.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, res.staging, 1,
                            &region);
  VkBufferMemoryBarrier host_barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  host_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host_barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host_barrier.buffer = res.staging;
  host_barrier.size = VK_WHOLE_SIZE;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0,
                          nullptr, 1, &host_barrier, 0, nullptr);
  fn.vkEndCommandBuffer(cmd);
  VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  vr = fn.vkCreateFence(d, &fence_info, nullptr, &res.fence);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkCreateFence", vr);
    return false;
  }
  {
    auto queue_acquisition = vulkan_device->AcquireQueue(family, 0);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    vr = fn.vkQueueSubmit(queue_acquisition.queue(), 1, &submit, res.fence);
    if (vr != VK_SUCCESS) {
      report = ErrorText("vkQueueSubmit", vr);
      return false;
    }
    vr = fn.vkWaitForFences(d, 1, &res.fence, VK_TRUE, UINT64_MAX);
    if (vr != VK_SUCCESS) {
      report = ErrorText("vkWaitForFences", vr);
      return false;
    }
  }
  void* mapped = nullptr;
  vr = fn.vkMapMemory(d, res.staging_memory, 0, kImageBytes, 0, &mapped);
  if (vr != VK_SUCCESS) {
    report = ErrorText("vkMapMemory", vr);
    return false;
  }
  const auto* pixels = static_cast<const uint8_t*>(mapped);
  size_t center = (size_t(kSize) * (kSize / 2) + (kSize / 2)) * 4;
  int r = pixels[center], g = pixels[center + 1], b = pixels[center + 2], a = pixels[center + 3];
  size_t matching = 0;
  auto near = [](int got, int expected) { return got >= expected - 1 && got <= expected + 1; };
  for (uint32_t i = 0; i < kSize * kSize; ++i) {
    const uint8_t* p = pixels + i * 4;
    if (near(p[0], 128) && near(p[1], 128) && near(p[2], 64) && near(p[3], 255)) ++matching;
  }
  fn.vkUnmapMemory(d, res.staging_memory);
  report = "descriptor test: center RGBA=" + std::to_string(r) + "," + std::to_string(g) + "," +
           std::to_string(b) + "," + std::to_string(a) + ", matching " + std::to_string(matching) +
           "/" + std::to_string(kSize * kSize) + " (expect 128,128,64,255)";
  return near(r, 128) && near(g, 128) && near(b, 64) && near(a, 255) &&
         matching == kSize * kSize;
}

}  // namespace t3dotm::vk
