#include "t3dotm_vk_shader_modules.h"

#include <rex/logging.h>
#include <rex/ui/vulkan/device.h>
#include <rex/x360/shader_entry.h>

namespace t3dotm::vk {

bool T3dotmVkShaderModuleCache::Initialize(const rex::ui::vulkan::VulkanDevice* device) {
  if (!device || device->device() == VK_NULL_HANDLE) return false;
  device_ = device;
  modules_.reserve(320);
  return true;
}

void T3dotmVkShaderModuleCache::Shutdown() {
  if (!device_) return;
  const auto& fn = device_->functions();
  for (const auto& entry : modules_) {
    if (entry.second != VK_NULL_HANDLE) fn.vkDestroyShaderModule(device_->device(), entry.second, nullptr);
  }
  modules_.clear();
  device_ = nullptr;
}

VkShaderModule T3dotmVkShaderModuleCache::Get(const rex::x360::EntradaShader& shader) {
  if (!device_ || shader.spirv.empty()) return VK_NULL_HANDLE;
  if (auto it = modules_.find(&shader); it != modules_.end()) return it->second;
  VkShaderModule module = VK_NULL_HANDLE;
  VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  info.codeSize = shader.spirv.size() * sizeof(uint32_t);
  info.pCode = shader.spirv.data();
  const VkResult vr = device_->functions().vkCreateShaderModule(device_->device(), &info, nullptr, &module);
  if (vr != VK_SUCCESS) {
    REXLOG_ERROR("[t3dotm_vk] vkCreateShaderModule shader {} failed (VkResult {})", shader.numero,
                 int(vr));
    return VK_NULL_HANDLE;
  }
  modules_.emplace(&shader, module);
  return module;
}

}  // namespace t3dotm::vk
