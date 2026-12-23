// v140: scaled resolve copy (RB_COPY_DEST_INFO.copy_dest_exp_bias) as a tiny Vulkan graphics
// pipeline. v138/v139 ran this pipeline in its own Begin→Submit→Wait with a shared descriptor set
// and UBO (flushing/resetting the whole draw batch around each copy). v139 logs showed these
// resolves are NOT rare: the menu issues two per frame (3C2 and 1E1 -> 190A0000), which collapsed
// batching and kept resetting the descriptor pool. v140 records the scaled copy into the same
// batched command buffer as the normal draws: the caller allocates a descriptor set from the main
// descriptor pool, and offset/scale/source-size are passed via push constants, so no UBO or
// immediate submission is needed. Regular exp_bias == 0 resolves remain the fast copy/blit path.
#pragma once

#include <map>
#include <string>

#include <rex/ui/vulkan/api.h>

#include "t3dotm_vk_image.h"

namespace rex::ui::vulkan {
class VulkanDevice;
}
namespace t3dotm::vk {
class T3dotmVkCommandRecorder;

class T3dotmVkResolveCopy {
 public:
  T3dotmVkResolveCopy() = default;
  T3dotmVkResolveCopy(const T3dotmVkResolveCopy&) = delete;
  T3dotmVkResolveCopy& operator=(const T3dotmVkResolveCopy&) = delete;
  ~T3dotmVkResolveCopy() { Shutdown(); }

  bool Initialize(const rex::ui::vulkan::VulkanDevice* device, std::string& error);
  void Shutdown();
  bool ready() const { return device_ != nullptr; }
  VkDescriptorSetLayout descriptor_set_layout() const { return descriptor_layout_; }

  // Records into the current batched command buffer (Begin is idempotent in batch mode).
  // descriptor_set must come from the renderer's main descriptor pool using descriptor_set_layout().
  bool Record(T3dotmVkImage& source, uint32_t x0, uint32_t y0, uint32_t width, uint32_t height,
              T3dotmVkImage& destination, uint32_t dx, uint32_t dy, float scale,
              T3dotmVkCommandRecorder* commands, VkDescriptorSet descriptor_set, std::string& error);

 private:
  VkPipeline GetPipeline(VkFormat format, std::string& error);

  const rex::ui::vulkan::VulkanDevice* device_ = nullptr;
  VkShaderModule vertex_shader_ = VK_NULL_HANDLE;
  VkShaderModule fragment_shader_ = VK_NULL_HANDLE;
  VkSampler sampler_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout descriptor_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
  std::map<VkFormat, VkPipeline> pipelines_;
};

}  // namespace t3dotm::vk
