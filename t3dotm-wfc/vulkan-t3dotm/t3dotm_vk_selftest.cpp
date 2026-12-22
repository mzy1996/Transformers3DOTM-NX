#include "t3dotm_vk_selftest.h"

#include <cstdint>
#include <cstring>
#include <string>

#include <rex/ui/vulkan/device.h>

#include "t3dotm_vk_descriptor_layout.h"
#include "t3dotm_vk_selftest_shaders.h"
#include "t3dotm_shader_pack.h"

namespace t3dotm::vk {
namespace {

constexpr uint32_t kSize = 64;
constexpr VkDeviceSize kImageBytes = uint64_t(kSize) * kSize * 4;

struct SmokeResources {
  const rex::ui::vulkan::VulkanDevice* vulkan_device = nullptr;
  VkDevice device = VK_NULL_HANDLE;
  T3dotmVkDescriptorLayouts layouts;
  VkRenderPass render_pass = VK_NULL_HANDLE;
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory image_memory = VK_NULL_HANDLE;
  VkImageView image_view = VK_NULL_HANDLE;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  VkShaderModule vs = VK_NULL_HANDLE;
  VkShaderModule ps = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkCommandPool command_pool = VK_NULL_HANDLE;
  VkBuffer staging_buffer = VK_NULL_HANDLE;
  VkDeviceMemory staging_memory = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;

  ~SmokeResources() {
    if (!vulkan_device || device == VK_NULL_HANDLE) return;
    const auto& fn = vulkan_device->functions();
    // On the success path vkWaitForFences already completed the only submission. On a failure path
    // the process is about to log the error and continue booting, so the test objects are abandoned
    // (their memory is device-local and released by the device at shutdown).
    if (fence) fn.vkDestroyFence(device, fence, nullptr);
    if (staging_buffer) fn.vkDestroyBuffer(device, staging_buffer, nullptr);
    if (staging_memory) fn.vkFreeMemory(device, staging_memory, nullptr);
    if (command_pool) fn.vkDestroyCommandPool(device, command_pool, nullptr);
    if (pipeline) fn.vkDestroyPipeline(device, pipeline, nullptr);
    if (ps) fn.vkDestroyShaderModule(device, ps, nullptr);
    if (vs) fn.vkDestroyShaderModule(device, vs, nullptr);
    if (framebuffer) fn.vkDestroyFramebuffer(device, framebuffer, nullptr);
    if (image_view) fn.vkDestroyImageView(device, image_view, nullptr);
    if (image) fn.vkDestroyImage(device, image, nullptr);
    if (image_memory) fn.vkFreeMemory(device, image_memory, nullptr);
    if (render_pass) fn.vkDestroyRenderPass(device, render_pass, nullptr);
    layouts.Destroy(vulkan_device);
  }
};

std::string ResultText(const char* step, VkResult result) {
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

VkShaderModule CreateModule(const rex::ui::vulkan::VulkanDevice* vd, const uint32_t* words, size_t count) {
  VkDevice device = vd->device();
  VkShaderModuleCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  info.codeSize = count * sizeof(uint32_t);
  info.pCode = words;
  VkShaderModule module = VK_NULL_HANDLE;
  if (vd->functions().vkCreateShaderModule(device, &info, nullptr, &module) != VK_SUCCESS)
    return VK_NULL_HANDLE;
  return module;
}

}  // namespace

bool RunT3dotmShaderPackProbe(const rex::ui::vulkan::VulkanDevice* const vulkan_device,
                           const std::filesystem::path& pack_path, std::string& report) {
  report.clear();
  if (!vulkan_device || vulkan_device->device() == VK_NULL_HANDLE) {
    report = "null VulkanDevice";
    return false;
  }
  ShaderPack pack;
  std::string error;
  if (!LoadShaderPack(pack_path, pack, error)) {
    report = "LoadShaderPack: " + error;
    return false;
  }
  const auto& fn = vulkan_device->functions();
  VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  size_t ok = 0, failed = 0;
  auto create_for = [&](const PackedShader& shader) {
    info.codeSize = shader.spirv.size() * sizeof(uint32_t);
    info.pCode = shader.spirv.data();
    VkShaderModule module = VK_NULL_HANDLE;
    const VkResult result = fn.vkCreateShaderModule(vulkan_device->device(), &info, nullptr, &module);
    if (result == VK_SUCCESS) {
      ++ok;
      fn.vkDestroyShaderModule(vulkan_device->device(), module, nullptr);
    } else {
      ++failed;
    }
  };
  for (const PackedShader& shader : pack.vertex_shaders) create_for(shader);
  for (const PackedShader& shader : pack.pixel_shaders) create_for(shader);
  report = "loaded " + std::to_string(pack.vertex_shaders.size()) + " VS + " +
           std::to_string(pack.pixel_shaders.size()) + " PS; VkShaderModule ok " +
           std::to_string(ok) + ", failed " + std::to_string(failed) + "; relocated $Globals " +
           std::to_string(pack.relocated_global_uniforms);
  return failed == 0;
}

namespace {

struct T3dotmPipelineProbeResources {
  const rex::ui::vulkan::VulkanDevice* vd = nullptr;
  T3dotmVkDescriptorLayouts layouts;
  VkRenderPass render_pass = VK_NULL_HANDLE;
  VkShaderModule vs = VK_NULL_HANDLE;
  VkShaderModule ps = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;

  ~T3dotmPipelineProbeResources() {
    if (!vd) return;
    const auto& fn = vd->functions();
    VkDevice d = vd->device();
    if (pipeline) fn.vkDestroyPipeline(d, pipeline, nullptr);
    if (ps) fn.vkDestroyShaderModule(d, ps, nullptr);
    if (vs) fn.vkDestroyShaderModule(d, vs, nullptr);
    if (render_pass) fn.vkDestroyRenderPass(d, render_pass, nullptr);
    layouts.Destroy(vd);
  }
};

}  // namespace

bool RunT3dotmPipelineProbe(const rex::ui::vulkan::VulkanDevice* const vulkan_device,
                         const std::filesystem::path& pack_path, std::string& report) {
  report.clear();
  if (!vulkan_device || vulkan_device->device() == VK_NULL_HANDLE) {
    report = "null VulkanDevice";
    return false;
  }
  ShaderPack pack;
  std::string error;
  if (!LoadShaderPack(pack_path, pack, error)) {
    report = "LoadShaderPack: " + error;
    return false;
  }
  const auto* vs = pack.Find(false, 0x91EEC5FA665F89DAull);
  const auto* ps = pack.Find(true, 0xEFD0F9A0A37C7C7Bull);
  if (!vs || !ps) {
    report = "final-pass VS/PS not found in shader pack";
    return false;
  }

  T3dotmPipelineProbeResources res;
  res.vd = vulkan_device;
  if (!res.layouts.Create(vulkan_device, error)) {
    report = error;
    return false;
  }
  const auto& fn = vulkan_device->functions();
  VkDevice d = vulkan_device->device();

  VkAttachmentDescription attachment{};
  attachment.format = VK_FORMAT_R8G8B8A8_UNORM;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &color_ref;
  VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  rpci.attachmentCount = 1;
  rpci.pAttachments = &attachment;
  rpci.subpassCount = 1;
  rpci.pSubpasses = &subpass;
  VkResult vr = fn.vkCreateRenderPass(d, &rpci, nullptr, &res.render_pass);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkCreateRenderPass(T3DOTM probe)", vr);
    return false;
  }
  res.vs = CreateModule(vulkan_device, vs->spirv.data(), vs->spirv.size());
  res.ps = CreateModule(vulkan_device, ps->spirv.data(), ps->spirv.size());
  if (!res.vs || !res.ps) {
    report = "vkCreateShaderModule failed for final-pass T3DOTM VS/PS";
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
  // Real value seen in the v95 3D5f2 final-composition trace.
  T3dotmVkSpecConstant spec(0x00008200u);
  stages[1].pSpecializationInfo = &spec.info;

  // Final VS main(): [[vk::location(0)]] float4 POSITION0, [[vk::location(4)]] float4 TEXCOORD0.
  VkVertexInputBindingDescription bindings[2]{{0, 16, VK_VERTEX_INPUT_RATE_VERTEX},
                                             {1, 16, VK_VERTEX_INPUT_RATE_VERTEX}};
  VkVertexInputAttributeDescription attributes[2]{
      {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0}, {4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0}};
  VkPipelineVertexInputStateCreateInfo vertex_input{
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  vertex_input.vertexBindingDescriptionCount = 2;
  vertex_input.pVertexBindingDescriptions = bindings;
  vertex_input.vertexAttributeDescriptionCount = 2;
  vertex_input.pVertexAttributeDescriptions = attributes;
  VkPipelineInputAssemblyStateCreateInfo input_assembly{
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkViewport viewport{0.0f, 0.0f, 1280.0f, 720.0f, 0.0f, 1.0f};
  VkRect2D scissor{{0, 0}, {1280, 720}};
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
    report = ResultText("vkCreateGraphicsPipelines(T3DOTM final VS+PS)", vr);
    return false;
  }
  report = "T3DOTM final-composition VS 91EEC5FA665F89DA + PS EFD0F9A0A37C7C7B (SpecId0=0x8200) "
           "VkPipeline created with T3dotmVkDescriptorLayouts";
  return true;
}

bool CheckVulkanQueueAlive(const rex::ui::vulkan::VulkanDevice* const vulkan_device,
                           std::string& report) {
  report.clear();
  if (!vulkan_device || vulkan_device->device() == VK_NULL_HANDLE) {
    report = "null VulkanDevice";
    return false;
  }
  const auto& fn = vulkan_device->functions();
  VkDevice d = vulkan_device->device();
  const uint32_t family = vulkan_device->queue_family_graphics_compute();
  VkCommandPool pool = VK_NULL_HANDLE;
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;
  VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
  pool_info.queueFamilyIndex = family;
  VkResult vr = fn.vkCreateCommandPool(d, &pool_info, nullptr, &pool);
  if (vr == VK_SUCCESS) {
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = pool;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    vr = fn.vkAllocateCommandBuffers(d, &alloc, &cmd);
  }
  if (vr == VK_SUCCESS) {
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vr = fn.vkBeginCommandBuffer(cmd, &begin);
  }
  if (vr == VK_SUCCESS) vr = fn.vkEndCommandBuffer(cmd);
  if (vr == VK_SUCCESS) {
    VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    vr = fn.vkCreateFence(d, &fence_info, nullptr, &fence);
  }
  if (vr == VK_SUCCESS) {
    auto queue = vulkan_device->AcquireQueue(family, 0);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    vr = fn.vkQueueSubmit(queue.queue(), 1, &submit, fence);
    if (vr == VK_SUCCESS) vr = fn.vkWaitForFences(d, 1, &fence, VK_TRUE, UINT64_MAX);
  }
  report = vr == VK_SUCCESS ? "queue submit/wait OK"
                            : "queue check " + std::to_string(static_cast<int>(vr));
  if (fence) fn.vkDestroyFence(d, fence, nullptr);
  if (pool) fn.vkDestroyCommandPool(d, pool, nullptr);
  return vr == VK_SUCCESS;
}

bool RunVulkanSmokeTest(const rex::ui::vulkan::VulkanDevice* const vulkan_device,
                        std::string& report) {
  report.clear();
  if (!vulkan_device) {
    report = "null VulkanDevice";
    return false;
  }
  VkDevice device = vulkan_device->device();
  uint32_t family = vulkan_device->queue_family_graphics_compute();
  if (device == VK_NULL_HANDLE || family == UINT32_MAX) {
    report = "no Vulkan device / graphics queue family";
    return false;
  }

  const auto& fn = vulkan_device->functions();
  const auto& ifn = vulkan_device->vulkan_instance()->functions();
  SmokeResources res;
  res.vulkan_device = vulkan_device;
  res.device = device;
  std::string error;
  if (!res.layouts.Create(vulkan_device, error)) {
    report = error;
    return false;
  }

  // A minimal render pass whose attachment becomes TRANSFER_SRC for the CPU readback.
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
  VkRenderPassCreateInfo render_pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  render_pass_info.attachmentCount = 1;
  render_pass_info.pAttachments = &attachment;
  render_pass_info.subpassCount = 1;
  render_pass_info.pSubpasses = &subpass;
  render_pass_info.dependencyCount = 1;
  render_pass_info.pDependencies = &dependency;
  VkResult vr = fn.vkCreateRenderPass(device, &render_pass_info, nullptr, &res.render_pass);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkCreateRenderPass", vr);
    return false;
  }

  VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image_info.imageType = VK_IMAGE_TYPE_2D;
  image_info.format = VK_FORMAT_R8G8B8A8_UNORM;
  image_info.extent = {kSize, kSize, 1};
  image_info.mipLevels = 1;
  image_info.arrayLayers = 1;
  image_info.samples = VK_SAMPLE_COUNT_1_BIT;
  image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
  image_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  vr = fn.vkCreateImage(device, &image_info, nullptr, &res.image);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkCreateImage", vr);
    return false;
  }
  VkMemoryRequirements requirements{};
  fn.vkGetImageMemoryRequirements(device, res.image, &requirements);
  VkPhysicalDeviceMemoryProperties memory_props{};
  ifn.vkGetPhysicalDeviceMemoryProperties(vulkan_device->physical_device(), &memory_props);
  const uint32_t image_type = FindMemoryType(memory_props, requirements.memoryTypeBits,
                                             VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (image_type == UINT32_MAX) {
    report = "no device-local memory type for image";
    return false;
  }
  VkMemoryAllocateInfo alloc_info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc_info.allocationSize = requirements.size;
  alloc_info.memoryTypeIndex = image_type;
  vr = fn.vkAllocateMemory(device, &alloc_info, nullptr, &res.image_memory);
  if (vr != VK_SUCCESS) {
    report = ResultText("fn.vkAllocateMemory(image)", vr);
    return false;
  }
  fn.vkBindImageMemory(device, res.image, res.image_memory, 0);

  VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view_info.image = res.image;
  view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view_info.format = VK_FORMAT_R8G8B8A8_UNORM;
  view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  view_info.subresourceRange.levelCount = 1;
  view_info.subresourceRange.layerCount = 1;
  vr = fn.vkCreateImageView(device, &view_info, nullptr, &res.image_view);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkCreateImageView", vr);
    return false;
  }
  VkFramebufferCreateInfo fb_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
  fb_info.renderPass = res.render_pass;
  fb_info.attachmentCount = 1;
  fb_info.pAttachments = &res.image_view;
  fb_info.width = kSize;
  fb_info.height = kSize;
  fb_info.layers = 1;
  vr = fn.vkCreateFramebuffer(device, &fb_info, nullptr, &res.framebuffer);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkCreateFramebuffer", vr);
    return false;
  }

  res.vs = CreateModule(vulkan_device, kSelftestVs, sizeof(kSelftestVs) / sizeof(kSelftestVs[0]));
  res.ps = CreateModule(vulkan_device, kSelftestPs, sizeof(kSelftestPs) / sizeof(kSelftestPs[0]));
  if (!res.vs || !res.ps) {
    report = "vkCreateShaderModule failed for selftest SPIR-V";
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
  vr = fn.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &res.pipeline);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkCreateGraphicsPipelines", vr);
    return false;
  }

  VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  pool_info.queueFamilyIndex = family;
  vr = fn.vkCreateCommandPool(device, &pool_info, nullptr, &res.command_pool);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkCreateCommandPool", vr);
    return false;
  }
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  VkCommandBufferAllocateInfo cmd_alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  cmd_alloc.commandPool = res.command_pool;
  cmd_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  cmd_alloc.commandBufferCount = 1;
  vr = fn.vkAllocateCommandBuffers(device, &cmd_alloc, &cmd);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkAllocateCommandBuffers", vr);
    return false;
  }

  VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  buffer_info.size = kImageBytes;
  buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  vr = fn.vkCreateBuffer(device, &buffer_info, nullptr, &res.staging_buffer);
  if (vr != VK_SUCCESS) {
    report = ResultText("fn.vkCreateBuffer(staging)", vr);
    return false;
  }
  fn.vkGetBufferMemoryRequirements(device, res.staging_buffer, &requirements);
  const uint32_t staging_type = FindMemoryType(
      memory_props, requirements.memoryTypeBits,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (staging_type == UINT32_MAX) {
    report = "no host-visible memory type for staging buffer";
    return false;
  }
  alloc_info.allocationSize = requirements.size;
  alloc_info.memoryTypeIndex = staging_type;
  vr = fn.vkAllocateMemory(device, &alloc_info, nullptr, &res.staging_memory);
  if (vr != VK_SUCCESS) {
    report = ResultText("fn.vkAllocateMemory(staging)", vr);
    return false;
  }
  fn.vkBindBufferMemory(device, res.staging_buffer, res.staging_memory, 0);

  VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vr = fn.vkBeginCommandBuffer(cmd, &begin_info);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkBeginCommandBuffer", vr);
    return false;
  }
  VkClearValue clear{};
  clear.color.float32[0] = 0.0f;
  clear.color.float32[1] = 0.0f;
  clear.color.float32[2] = 0.0f;
  clear.color.float32[3] = 0.0f;
  VkRenderPassBeginInfo pass_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  pass_begin.renderPass = res.render_pass;
  pass_begin.framebuffer = res.framebuffer;
  pass_begin.renderArea.extent = {kSize, kSize};
  pass_begin.clearValueCount = 1;
  pass_begin.pClearValues = &clear;
  fn.vkCmdBeginRenderPass(cmd, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, res.pipeline);
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  fn.vkCmdEndRenderPass(cmd);

  VkImageMemoryBarrier image_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  image_barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  image_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  image_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  image_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  image_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  image_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  image_barrier.image = res.image;
  image_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  image_barrier.subresourceRange.levelCount = 1;
  image_barrier.subresourceRange.layerCount = 1;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                       &image_barrier);
  VkBufferImageCopy region{};
  region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  region.imageSubresource.layerCount = 1;
  region.imageExtent = {kSize, kSize, 1};
  fn.vkCmdCopyImageToBuffer(cmd, res.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         res.staging_buffer, 1, &region);
  VkBufferMemoryBarrier buffer_barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  buffer_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  buffer_barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  buffer_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  buffer_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  buffer_barrier.buffer = res.staging_buffer;
  buffer_barrier.offset = 0;
  buffer_barrier.size = VK_WHOLE_SIZE;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0,
                       nullptr, 1, &buffer_barrier, 0, nullptr);
  vr = fn.vkEndCommandBuffer(cmd);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkEndCommandBuffer", vr);
    return false;
  }

  VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  vr = fn.vkCreateFence(device, &fence_info, nullptr, &res.fence);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkCreateFence", vr);
    return false;
  }
  {
    auto queue_acquisition = vulkan_device->AcquireQueue(family, 0);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    vr = fn.vkQueueSubmit(queue_acquisition.queue(), 1, &submit, res.fence);
    if (vr != VK_SUCCESS) {
      report = ResultText("vkQueueSubmit", vr);
      return false;
    }
    vr = fn.vkWaitForFences(device, 1, &res.fence, VK_TRUE, UINT64_MAX);
    if (vr != VK_SUCCESS) {
      report = ResultText("vkWaitForFences", vr);
      return false;
    }
  }

  void* mapped = nullptr;
  vr = fn.vkMapMemory(device, res.staging_memory, 0, kImageBytes, 0, &mapped);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkMapMemory", vr);
    return false;
  }
  const auto* pixels = static_cast<const uint8_t*>(mapped);
  const size_t center = (size_t(kSize) * (kSize / 2) + (kSize / 2)) * 4;
  const int r = pixels[center], g = pixels[center + 1], b = pixels[center + 2],
            a = pixels[center + 3];
  size_t matching = 0;
  // NVK converts 0.5 to UNORM 127 here (0.5*255=127.5, round-to-even). Accept +-1 LSB.
  auto near = [](int got, int expected) { return got >= expected - 1 && got <= expected + 1; };
  for (uint32_t i = 0; i < kSize * kSize; ++i) {
    const uint8_t* p = pixels + i * 4;
    if (near(p[0], 64) && near(p[1], 128) && near(p[2], 191) && near(p[3], 255)) ++matching;
  }
  fn.vkUnmapMemory(device, res.staging_memory);

  report = "rendered 64x64 full-screen triangle, center RGBA=" + std::to_string(r) + "," +
           std::to_string(g) + "," + std::to_string(b) + "," + std::to_string(a) + ", matching " +
           std::to_string(matching) + "/" + std::to_string(kSize * kSize) + " pixels";
  return near(r, 64) && near(g, 128) && near(b, 191) && near(a, 255) &&
         matching == kSize * kSize;
}

}  // namespace t3dotm::vk
