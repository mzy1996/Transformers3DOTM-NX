// Descriptor pool for the VulkanT3dotm draw binder: set0 12 sampled images, set1 12 samplers,
// set2 one UBO ($Globals), set3 empty, set4 three dynamic UBOs. Reset per frame eventually.
#pragma once

#include <string>

#include <rex/ui/vulkan/api.h>

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vk {

class T3dotmVkDescriptorPool {
 public:
  T3dotmVkDescriptorPool() = default;
  T3dotmVkDescriptorPool(const T3dotmVkDescriptorPool&) = delete;
  T3dotmVkDescriptorPool& operator=(const T3dotmVkDescriptorPool&) = delete;

  bool Initialize(const rex::ui::vulkan::VulkanDevice* device, uint32_t max_sets,
                  std::string& error);
  void Shutdown();
  bool initialized() const { return pool_ != VK_NULL_HANDLE; }

  VkDescriptorSet Allocate(VkDescriptorSetLayout layout);
  void Reset();

 private:
  const rex::ui::vulkan::VulkanDevice* device_ = nullptr;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  uint32_t max_sets_ = 0;
};

}  // namespace t3dotm::vk
