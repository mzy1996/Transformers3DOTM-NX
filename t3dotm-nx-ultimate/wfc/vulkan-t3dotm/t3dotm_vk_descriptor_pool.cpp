#include "t3dotm_vk_descriptor_pool.h"

#include <rex/ui/vulkan/device.h>

namespace t3dotm::vk {

bool T3dotmVkDescriptorPool::Initialize(const rex::ui::vulkan::VulkanDevice* device, uint32_t max_sets,
                                    std::string& error) {
  if (!device || !max_sets) {
    error = "T3dotmVkDescriptorPool: invalid arguments";
    return false;
  }
  device_ = device;
  max_sets_ = max_sets;
  VkDescriptorPoolSize sizes[5]{};
  sizes[0].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
  sizes[0].descriptorCount = 12 * max_sets;
  sizes[1].type = VK_DESCRIPTOR_TYPE_SAMPLER;
  sizes[1].descriptorCount = 12 * max_sets;
  sizes[2].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
  sizes[2].descriptorCount = max_sets;
  sizes[3].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
  sizes[3].descriptorCount = 3 * max_sets;
  // v141: the batched exp_bias scaled-resolve copy uses one COMBINED_IMAGE_SAMPLER set per copy
  // (see T3dotmVkResolveCopy::descriptor_set_layout), allocated from this same pool. Without this
  // budget v140's allocation would always fail with VK_ERROR_OUT_OF_POOL_MEMORY.
  sizes[4].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  sizes[4].descriptorCount = max_sets;
  VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  info.maxSets = max_sets;
  info.poolSizeCount = 5;
  info.pPoolSizes = sizes;
  const VkResult vr = device_->functions().vkCreateDescriptorPool(device_->device(), &info, nullptr,
                                                                   &pool_);
  if (vr != VK_SUCCESS) {
    error = "vkCreateDescriptorPool failed (VkResult " + std::to_string(int(vr)) + ")";
    device_ = nullptr;
    pool_ = VK_NULL_HANDLE;
    max_sets_ = 0;
    return false;
  }
  return true;
}

void T3dotmVkDescriptorPool::Shutdown() {
  if (device_ && pool_) device_->functions().vkDestroyDescriptorPool(device_->device(), pool_, nullptr);
  pool_ = VK_NULL_HANDLE;
  device_ = nullptr;
  max_sets_ = 0;
}

VkDescriptorSet T3dotmVkDescriptorPool::Allocate(VkDescriptorSetLayout layout) {
  if (!device_ || !pool_ || !layout) return VK_NULL_HANDLE;
  VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  info.descriptorPool = pool_;
  info.descriptorSetCount = 1;
  info.pSetLayouts = &layout;
  VkDescriptorSet set = VK_NULL_HANDLE;
  const VkResult vr = device_->functions().vkAllocateDescriptorSets(device_->device(), &info, &set);
  return vr == VK_SUCCESS ? set : VK_NULL_HANDLE;
}

void T3dotmVkDescriptorPool::Reset() {
  if (device_ && pool_) device_->functions().vkResetDescriptorPool(device_->device(), pool_, 0);
}

}  // namespace t3dotm::vk
