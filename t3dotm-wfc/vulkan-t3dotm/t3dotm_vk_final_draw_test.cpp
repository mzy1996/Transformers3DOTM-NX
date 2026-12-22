#include "t3dotm_vk_final_draw_test.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/ui/vulkan/device.h>

#include "t3dotm_vk_descriptor_layout.h"
#include "t3dotm_shader_pack.h"

namespace t3dotm::vk {
namespace {

constexpr uint32_t kSize = 64;
constexpr VkDeviceSize kImageBytes = uint64_t(kSize) * kSize * 4;
constexpr uint64_t kFinalVsKey = 0x91EEC5FA665F89DAull;
constexpr uint64_t kFinalPsKey = 0xEFD0F9A0A37C7C7Bull;
constexpr uint32_t kFinalSpec = 0x00008200u;

struct DrawTestResources {
  const rex::ui::vulkan::VulkanDevice* vd = nullptr;
  T3dotmVkDescriptorLayouts layouts;
  VkRenderPass render_pass = VK_NULL_HANDLE;
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory image_memory = VK_NULL_HANDLE;
  VkImageView image_view = VK_NULL_HANDLE;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  std::array<VkImage, 4> textures{};
  std::array<VkDeviceMemory, 4> texture_memories{};
  std::array<VkImageView, 4> texture_views{};
  VkSampler sampler = VK_NULL_HANDLE;
  std::array<VkBuffer, 3> ubos{};
  std::array<VkDeviceMemory, 3> ubo_memories{};
  VkBuffer globals_ubo = VK_NULL_HANDLE;
  VkDeviceMemory globals_memory = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkShaderModule vs = VK_NULL_HANDLE;
  VkShaderModule ps = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  VkBuffer vertices = VK_NULL_HANDLE;
  VkDeviceMemory vertices_memory = VK_NULL_HANDLE;
  VkBuffer staging = VK_NULL_HANDLE;
  VkDeviceMemory staging_memory = VK_NULL_HANDLE;
  VkCommandPool command_pool = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;

  ~DrawTestResources() {
    if (!vd) return;
    const auto& fn = vd->functions();
    VkDevice d = vd->device();
    if (fence) fn.vkDestroyFence(d, fence, nullptr);
    if (command_pool) fn.vkDestroyCommandPool(d, command_pool, nullptr);
    if (staging) fn.vkDestroyBuffer(d, staging, nullptr);
    if (staging_memory) fn.vkFreeMemory(d, staging_memory, nullptr);
    if (vertices) fn.vkDestroyBuffer(d, vertices, nullptr);
    if (vertices_memory) fn.vkFreeMemory(d, vertices_memory, nullptr);
    if (pipeline) fn.vkDestroyPipeline(d, pipeline, nullptr);
    if (ps) fn.vkDestroyShaderModule(d, ps, nullptr);
    if (vs) fn.vkDestroyShaderModule(d, vs, nullptr);
    if (pool) fn.vkDestroyDescriptorPool(d, pool, nullptr);
    if (globals_ubo) fn.vkDestroyBuffer(d, globals_ubo, nullptr);
    if (globals_memory) fn.vkFreeMemory(d, globals_memory, nullptr);
    for (int i = 2; i >= 0; --i) {
      if (ubos[i]) fn.vkDestroyBuffer(d, ubos[i], nullptr);
      if (ubo_memories[i]) fn.vkFreeMemory(d, ubo_memories[i], nullptr);
    }
    if (sampler) fn.vkDestroySampler(d, sampler, nullptr);
    for (int i = 3; i >= 0; --i) {
      if (texture_views[i]) fn.vkDestroyImageView(d, texture_views[i], nullptr);
      if (textures[i]) fn.vkDestroyImage(d, textures[i], nullptr);
      if (texture_memories[i]) fn.vkFreeMemory(d, texture_memories[i], nullptr);
    }
    if (framebuffer) fn.vkDestroyFramebuffer(d, framebuffer, nullptr);
    if (image_view) fn.vkDestroyImageView(d, image_view, nullptr);
    if (image) fn.vkDestroyImage(d, image, nullptr);
    if (image_memory) fn.vkFreeMemory(d, image_memory, nullptr);
    if (render_pass) fn.vkDestroyRenderPass(d, render_pass, nullptr);
    layouts.Destroy(vd);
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

bool CreateImage(const rex::ui::vulkan::VulkanDevice* vd,
                 const VkPhysicalDeviceMemoryProperties& props, VkFormat format, VkExtent3D extent,
                 VkImageUsageFlags usage, VkImageType image_type, VkImageViewType view_type,
                 VkImage& image, VkDeviceMemory& memory, VkImageView& view, std::string& error) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = image_type;
  info.format = format;
  info.extent = extent;
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  const auto& fn = vd->functions();
  VkResult vr = fn.vkCreateImage(vd->device(), &info, nullptr, &image);
  if (vr != VK_SUCCESS) {
    error = ResultText("vkCreateImage", vr);
    return false;
  }
  VkMemoryRequirements req{};
  fn.vkGetImageMemoryRequirements(vd->device(), image, &req);
  const uint32_t type =
      FindMemoryType(props, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (type == UINT32_MAX) {
    error = "no device-local memory type";
    return false;
  }
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = type;
  vr = fn.vkAllocateMemory(vd->device(), &alloc, nullptr, &memory);
  if (vr != VK_SUCCESS) {
    error = ResultText("vkAllocateMemory(image)", vr);
    return false;
  }
  fn.vkBindImageMemory(vd->device(), image, memory, 0);
  VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view_info.image = image;
  view_info.viewType = view_type;
  view_info.format = format;
  view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  view_info.subresourceRange.levelCount = 1;
  view_info.subresourceRange.layerCount = 1;
  vr = fn.vkCreateImageView(vd->device(), &view_info, nullptr, &view);
  if (vr != VK_SUCCESS) {
    error = ResultText("vkCreateImageView", vr);
    return false;
  }
  return true;
}

bool CreateHostBuffer(const rex::ui::vulkan::VulkanDevice* vd,
                      const VkPhysicalDeviceMemoryProperties& props, VkDeviceSize size,
                      VkBufferUsageFlags usage, VkBuffer& buffer, VkDeviceMemory& memory,
                      std::string& error) {
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = size;
  info.usage = usage;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  const auto& fn = vd->functions();
  VkResult vr = fn.vkCreateBuffer(vd->device(), &info, nullptr, &buffer);
  if (vr != VK_SUCCESS) {
    error = ResultText("vkCreateBuffer", vr);
    return false;
  }
  VkMemoryRequirements req{};
  fn.vkGetBufferMemoryRequirements(vd->device(), buffer, &req);
  const uint32_t type = FindMemoryType(
      props, req.memoryTypeBits,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (type == UINT32_MAX) {
    error = "no host-visible memory type for buffer";
    return false;
  }
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = type;
  vr = fn.vkAllocateMemory(vd->device(), &alloc, nullptr, &memory);
  if (vr != VK_SUCCESS) {
    error = ResultText("vkAllocateMemory(buffer)", vr);
    return false;
  }
  fn.vkBindBufferMemory(vd->device(), buffer, memory, 0);
  return true;
}

void* MapHost(const rex::ui::vulkan::VulkanDevice* vd, VkDeviceMemory memory, VkDeviceSize size) {
  void* mapped = nullptr;
  if (vd->functions().vkMapMemory(vd->device(), memory, 0, size, 0, &mapped) != VK_SUCCESS) {
    return nullptr;
  }
  return mapped;
}

}  // namespace

bool RunT3dotmFinalDrawTest(const rex::ui::vulkan::VulkanDevice* const vulkan_device,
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
  const auto* vs_entry = pack.Find(false, kFinalVsKey);
  const auto* ps_entry = pack.Find(true, kFinalPsKey);
  if (!vs_entry || !ps_entry) {
    report = "final-composition VS/PS not found";
    return false;
  }
  const auto& fn = vulkan_device->functions();
  const auto& ifn = vulkan_device->vulkan_instance()->functions();
  VkDevice d = vulkan_device->device();
  const uint32_t family = vulkan_device->queue_family_graphics_compute();
  DrawTestResources res;
  res.vd = vulkan_device;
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
    report = ResultText("vkCreateRenderPass", vr);
    return false;
  }

  if (!CreateImage(vulkan_device, memory_props, VK_FORMAT_R8G8B8A8_UNORM, {kSize, kSize, 1},
                   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                   VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, res.image, res.image_memory,
                   res.image_view, error)) {
    report = error;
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
    report = ResultText("vkCreateFramebuffer", vr);
    return false;
  }

  for (int i = 0; i < 4; ++i) {
    // EFD0's HLSL declares g_S1_Textura as Texture3D<float4>, the others as Texture2D. A 2D view
    // for S1 is a shader/image mismatch: NVK faults with an MMU error on the next queue submit.
    const bool is_3d = i == 1;
    if (!CreateImage(vulkan_device, memory_props, VK_FORMAT_R8G8B8A8_UNORM, {1, 1, 1},
                     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                     is_3d ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D,
                     is_3d ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D,
                     res.textures[i], res.texture_memories[i], res.texture_views[i], error)) {
      report = error;
      return false;
    }
  }
  VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler_info.magFilter = VK_FILTER_LINEAR;
  sampler_info.minFilter = VK_FILTER_LINEAR;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.maxLod = 0.0f;
  vr = fn.vkCreateSampler(d, &sampler_info, nullptr, &res.sampler);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkCreateSampler", vr);
    return false;
  }

  const VkDeviceSize ubo_sizes[3]{4096, 4096, 512};
  for (int i = 0; i < 3; ++i) {
    if (!CreateHostBuffer(vulkan_device, memory_props, ubo_sizes[i], VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                          res.ubos[i], res.ubo_memories[i], error)) {
      report = error;
      return false;
    }
    void* mapped = MapHost(vulkan_device, res.ubo_memories[i], ubo_sizes[i]);
    if (!mapped) {
      report = "vkMapMemory(UBO) failed";
      return false;
    }
    std::memset(mapped, 0, static_cast<size_t>(ubo_sizes[i]));
    if (i == 1) {
      // The v95 log's EFD0 final-composite PS constants (the logged subset: v0..v8 and v253..255).
      // Everything else is zero, so this is only a synthetic shader exercise, not the game image.
      const float kPsConstants[256 * 4] = {
          // Filled below via the helper table to keep each line readable.
      };
      (void)kPsConstants;
      float* f = static_cast<float*>(mapped);
      const float table[][16] = {
          {1,0,0,0, 0.5f,-0.5f,0.500845f,0.500481f, 0,0,0.01001f,1.00099e-05f, 1,1,1,1},
          {0,0,0,0, 1,0.867136f,0.965815f,10, 0.96875f,0.015625f,1,0, 0.454545f,0,0,0},
          {0,0,0.999038f,0.998311f, 0,0,0,0, 0,0,0,0, 0,0,0,0},
      };
      std::memcpy(f, table[0], 64);
      std::memcpy(f + 4 * 4, table[1], 64);
      std::memcpy(f + 8 * 4, table[2], 64);
      f[253 * 4 + 0] = 0.06f;
      f[253 * 4 + 1] = 0.22f;
      f[253 * 4 + 2] = -0.0384334f;
      f[253 * 4 + 3] = 0.002f;
      f[254 * 4 + 0] = 0.125f;
      f[254 * 4 + 1] = -3.0f;
      f[254 * 4 + 2] = 0.0001f;
      f[254 * 4 + 3] = 1.153f;
      f[255 * 4 + 0] = 0.11f;
      f[255 * 4 + 1] = 0.3f;
      f[255 * 4 + 2] = 0.59f;
      f[255 * 4 + 3] = 0.03f;
    }
    if (i == 2) {
      auto* shared = static_cast<float*>(mapped);
      auto set_u32 = [&](uint32_t byte_offset, uint32_t bits) {
        std::memcpy(reinterpret_cast<uint8_t*>(mapped) + byte_offset, &bits, 4);
      };
      (void)shared;
      // g_NdcScale = (1,1) at shared bytes 280,284; g_NdcOffset = 0 at 288,292.
      set_u32(280, 0x3F800000u);
      set_u32(284, 0x3F800000u);
      // Identity input remaps for location 0 and 4 (0xFFF).
      set_u32(296, 0xFFFu);
      set_u32(296 + 4 * 4, 0xFFFu);
      // Z remap: z*0.5 + 0.5*w.
      set_u32(492, 0x3F000000u);
      set_u32(508, 0x3F000000u);
    }
    fn.vkUnmapMemory(d, res.ubo_memories[i]);
  }

  // The loader relocated the 41 VS shaders' implicit $Globals uniform from set0 binding0 (where
  // pixel shaders have g_S0_Textura) to set2 binding0. Its single struct member is the HLSL
  // global `g_ManualesR0 = 2`; bind a zeroed uniform buffer with that uint at offset 0.
  if (!CreateHostBuffer(vulkan_device, memory_props, 16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                        res.globals_ubo, res.globals_memory, error)) {
    report = error;
    return false;
  }
  void* globals_map = MapHost(vulkan_device, res.globals_memory, 16);
  if (!globals_map) {
    report = "vkMapMemory(globals UBO) failed";
    return false;
  }
  std::memset(globals_map, 0, 16);
  const uint32_t manuales_r0 = 2;
  std::memcpy(globals_map, &manuales_r0, sizeof(manuales_r0));
  fn.vkUnmapMemory(d, res.globals_memory);

  VkDescriptorPoolSize sizes[4]{
      {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kMaxTextureBindings},
      {VK_DESCRIPTOR_TYPE_SAMPLER, kMaxTextureBindings},
      {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
      {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kUniformBufferBindings}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 4;
  pool_info.poolSizeCount = 4;
  pool_info.pPoolSizes = sizes;
  vr = fn.vkCreateDescriptorPool(d, &pool_info, nullptr, &res.pool);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkCreateDescriptorPool", vr);
    return false;
  }
  VkDescriptorSetLayout set_layouts[4]{res.layouts.textures, res.layouts.samplers,
                                      res.layouts.globals, res.layouts.uniforms};
  VkDescriptorSet sets[4]{};
  VkDescriptorSetAllocateInfo set_alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  set_alloc.descriptorPool = res.pool;
  set_alloc.descriptorSetCount = 4;
  set_alloc.pSetLayouts = set_layouts;
  vr = fn.vkAllocateDescriptorSets(d, &set_alloc, sets);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkAllocateDescriptorSets", vr);
    return false;
  }
  std::array<VkDescriptorImageInfo, 4> image_infos{};
  std::array<VkDescriptorImageInfo, 4> sampler_infos{};
  for (int i = 0; i < 4; ++i) {
    image_infos[i].imageView = res.texture_views[i];
    image_infos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    sampler_infos[i].sampler = res.sampler;
  }
  VkDescriptorBufferInfo buffer_infos[3]{};
  for (int i = 0; i < 3; ++i) {
    buffer_infos[i].buffer = res.ubos[i];
    buffer_infos[i].offset = 0;
    buffer_infos[i].range = ubo_sizes[i];
  }
  VkDescriptorBufferInfo globals_desc{};
  globals_desc.buffer = res.globals_ubo;
  globals_desc.offset = 0;
  globals_desc.range = 16;
  std::array<VkWriteDescriptorSet, 4> writes{};
  writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[0].dstSet = sets[0];
  writes[0].dstBinding = 0;
  writes[0].descriptorCount = 4;
  writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
  writes[0].pImageInfo = image_infos.data();
  writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[1].dstSet = sets[1];
  writes[1].dstBinding = 0;
  writes[1].descriptorCount = 4;
  writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
  writes[1].pImageInfo = sampler_infos.data();
  writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[2].dstSet = sets[2];
  writes[2].dstBinding = 0;
  writes[2].descriptorCount = 1;
  writes[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
  writes[2].pBufferInfo = &globals_desc;
  writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[3].dstSet = sets[3];
  writes[3].dstBinding = 0;
  writes[3].descriptorCount = 3;
  writes[3].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
  writes[3].pBufferInfo = buffer_infos;
  fn.vkUpdateDescriptorSets(d, 4, writes.data(), 0, nullptr);

  res.vs = CreateModule(vulkan_device, vs_entry->spirv.data(), vs_entry->spirv.size());
  res.ps = CreateModule(vulkan_device, ps_entry->spirv.data(), ps_entry->spirv.size());
  if (!res.vs || !res.ps) {
    report = "vkCreateShaderModule failed for final VS/PS";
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
  T3dotmVkSpecConstant spec(kFinalSpec);
  stages[1].pSpecializationInfo = &spec.info;
  VkVertexInputBindingDescription bindings[2]{{0, 32, VK_VERTEX_INPUT_RATE_VERTEX},
                                             {1, 32, VK_VERTEX_INPUT_RATE_VERTEX}};
  VkVertexInputAttributeDescription attributes[2]{
      {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0}, {4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16}};
  VkPipelineVertexInputStateCreateInfo vertex_input{
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  vertex_input.vertexBindingDescriptionCount = 2;
  vertex_input.pVertexBindingDescriptions = bindings;
  vertex_input.vertexAttributeDescriptionCount = 2;
  vertex_input.pVertexAttributeDescriptions = attributes;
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
    report = ResultText("vkCreateGraphicsPipelines(final draw test)", vr);
    return false;
  }

  // One interleaved 3-vertex full-screen triangle: float4 POSITION0 then float4 TEXCOORD0.
  const float kVertices[3][8] = {
      {-1.0f, -1.0f, 0.5f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f},
      {3.0f, -1.0f, 0.5f, 1.0f, 2.0f, 0.0f, 0.0f, 0.0f},
      {-1.0f, 3.0f, 0.5f, 1.0f, 0.0f, 2.0f, 0.0f, 0.0f}};
  if (!CreateHostBuffer(vulkan_device, memory_props, sizeof(kVertices),
                        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, res.vertices, res.vertices_memory,
                        error)) {
    report = error;
    return false;
  }
  void* vertex_map = MapHost(vulkan_device, res.vertices_memory, sizeof(kVertices));
  if (!vertex_map) {
    report = "vkMapMemory(vertex buffer) failed";
    return false;
  }
  std::memcpy(vertex_map, kVertices, sizeof(kVertices));
  fn.vkUnmapMemory(d, res.vertices_memory);
  if (!CreateHostBuffer(vulkan_device, memory_props, kImageBytes,
                        VK_BUFFER_USAGE_TRANSFER_DST_BIT, res.staging, res.staging_memory,
                        error)) {
    report = error;
    return false;
  }
  VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  cpci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  cpci.queueFamilyIndex = family;
  vr = fn.vkCreateCommandPool(d, &cpci, nullptr, &res.command_pool);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkCreateCommandPool", vr);
    return false;
  }
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  VkCommandBufferAllocateInfo cmd_alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  cmd_alloc.commandPool = res.command_pool;
  cmd_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  cmd_alloc.commandBufferCount = 1;
  vr = fn.vkAllocateCommandBuffers(d, &cmd_alloc, &cmd);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkAllocateCommandBuffers", vr);
    return false;
  }

  VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  fn.vkBeginCommandBuffer(cmd, &begin_info);
  for (int i = 0; i < 4; ++i) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = res.textures[i];
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.levelCount = 1;
    b.subresourceRange.layerCount = 1;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkClearColorValue white{};
    white.float32[0] = 0.5f;
    white.float32[1] = 0.75f;
    white.float32[2] = 0.25f;
    white.float32[3] = 1.0f;
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fn.vkCmdClearColorImage(cmd, res.textures[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &white, 1,
                            &range);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                            &b);
  }
  VkClearValue clear{};
  clear.color.float32[0] = 1.0f;
  clear.color.float32[1] = 0.0f;
  clear.color.float32[2] = 1.0f;
  clear.color.float32[3] = 1.0f;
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
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, res.layouts.pipeline_layout, 2,
                             1, &sets[2], 0, nullptr);
  const uint32_t dyn_offsets[3]{0, 0, 0};
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, res.layouts.pipeline_layout, 4,
                             1, &sets[3], 3, dyn_offsets);
  const VkBuffer vbs[2]{res.vertices, res.vertices};
  // Attribute location 4 already has attribute offset 16 (TEXCOORD0 is the second float4 of
  // each 32-byte interleaved vertex). Binding 1 must therefore use vertex-buffer offset 0 too.
  // v110 used offset 16 here AND attribute offset 16: vertex 2 read bytes 96..111 of a 96-byte
  // buffer, which produced the NVK MMU fault reported after the final-draw probe.
  const VkDeviceSize vb_offsets[2]{0, 0};
  fn.vkCmdBindVertexBuffers(cmd, 0, 2, vbs, vb_offsets);
  fn.vkCmdDraw(cmd, 3, 1, 0, 0);
  fn.vkCmdEndRenderPass(cmd);

  VkImageMemoryBarrier out_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  out_barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  out_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  out_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  out_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  out_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  out_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  out_barrier.image = res.image;
  out_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  out_barrier.subresourceRange.levelCount = 1;
  out_barrier.subresourceRange.layerCount = 1;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                          &out_barrier);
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
    vr = fn.vkWaitForFences(d, 1, &res.fence, VK_TRUE, UINT64_MAX);
    if (vr != VK_SUCCESS) {
      report = ResultText("vkWaitForFences", vr);
      return false;
    }
  }
  void* mapped = nullptr;
  vr = fn.vkMapMemory(d, res.staging_memory, 0, kImageBytes, 0, &mapped);
  if (vr != VK_SUCCESS) {
    report = ResultText("vkMapMemory", vr);
    return false;
  }
  const auto* pixels = static_cast<const uint8_t*>(mapped);
  size_t non_clear = 0;
  size_t alpha_zero = 0;
  for (uint32_t i = 0; i < kSize * kSize; ++i) {
    const uint8_t* p = pixels + i * 4;
    if (!(p[0] == 255 && p[1] == 0 && p[2] == 255 && p[3] == 255)) {
      ++non_clear;
      if (p[3] == 0) ++alpha_zero;
    }
  }
  const size_t center = (size_t(kSize) * (kSize / 2) + (kSize / 2)) * 4;
  const int cr = pixels[center], cg = pixels[center + 1], cb = pixels[center + 2],
            ca = pixels[center + 3];
  fn.vkUnmapMemory(d, res.staging_memory);
  report = "real T3DOTM PS EFD0F9A0A37C7C7B: non-clear " + std::to_string(non_clear) + "/" +
           std::to_string(kSize * kSize) + " pixels, center RGBA=" + std::to_string(cr) + "," +
           std::to_string(cg) + "," + std::to_string(cb) + "," + std::to_string(ca) + ", alpha0 " +
           std::to_string(alpha_zero);
  return non_clear > 0;
}

}  // namespace t3dotm::vk
