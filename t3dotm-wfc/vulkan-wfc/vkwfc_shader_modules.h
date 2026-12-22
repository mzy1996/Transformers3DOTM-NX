// VkShaderModule cache for VulkanWfc. Modules are made from the in-memory relocated ShaderPack
// entries (WFC SPIR-V; $Globals already moved to set2 binding0 for 41 vertex shaders).
#pragma once

#include <string>
#include <unordered_map>

#include <rex/ui/vulkan/api.h>

namespace rex::ui::vulkan {
class VulkanDevice;
}
namespace rex::x360 {
struct EntradaShader;
}

namespace t3dotm::vkwfc {

class WfcVkShaderModuleCache {
 public:
  WfcVkShaderModuleCache() = default;
  WfcVkShaderModuleCache(const WfcVkShaderModuleCache&) = delete;
  WfcVkShaderModuleCache& operator=(const WfcVkShaderModuleCache&) = delete;

  bool Initialize(const rex::ui::vulkan::VulkanDevice* device);
  void Shutdown();
  // Returns VK_NULL_HANDLE on a vkCreateShaderModule failure (logged once per failure).
  VkShaderModule Get(const rex::x360::EntradaShader& shader);
  size_t size() const { return modules_.size(); }

 private:
  const rex::ui::vulkan::VulkanDevice* device_ = nullptr;
  std::unordered_map<const rex::x360::EntradaShader*, VkShaderModule> modules_;
};

}  // namespace t3dotm::vkwfc
