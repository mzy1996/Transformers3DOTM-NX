// VulkanWfc render-target table. Mirrors RenderDk::DestinoColor / DestinoProfundidad:
// one VkImage per key (base << 20 | format << 16 | pitch), height from WfcVkTargetHeight.
// Kept separate from image-transition / draw logic so the target table can be unit-compiled and
// later used by Copiar, Dibujar and Presentar without deko3d types.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

#include "vkwfc_image.h"

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vkwfc {

struct WfcVkRenderTarget {
  WfcVkImage image;
  uint64_t key = 0;
  uint32_t base = 0;
  uint32_t format = 0;
  uint32_t pitch = 0;
  uint32_t height = 0;
  bool depth = false;
};

class WfcVkTargetCache {
 public:
  WfcVkTargetCache() = default;
  WfcVkTargetCache(const WfcVkTargetCache&) = delete;
  WfcVkTargetCache& operator=(const WfcVkTargetCache&) = delete;

  bool Initialize(const rex::ui::vulkan::VulkanDevice* device, std::string& error);
  bool initialized() const { return device_ != nullptr; }
  void Shutdown();

  // Returns the existing target for the key or creates one. nullptr when the format is not
  // supported (the caller rejects the operation, like RenderDk's Rechazar paths).
  WfcVkRenderTarget* GetColorTarget(uint32_t base, uint32_t format, uint32_t pitch);
  WfcVkRenderTarget* GetDepthTarget(uint32_t base, uint32_t format, uint32_t pitch);
  // v177: lookup without creating; used by the end-of-frame depth reset.
  WfcVkRenderTarget* FindDepthTarget(uint32_t base, uint32_t format, uint32_t pitch);

  size_t color_target_count() const { return colors_.size(); }
  size_t depth_target_count() const { return depths_.size(); }
  const std::unordered_map<uint64_t, WfcVkRenderTarget>& colors() const { return colors_; }
  const std::unordered_map<uint64_t, WfcVkRenderTarget>& depths() const { return depths_; }
  const rex::ui::vulkan::VulkanDevice* device() const { return device_; }
  const std::string& last_error() const { return last_error_; }

  // Host-side diagnostics for the rejected-format case; matches RenderDk's cause ranges roughly.
  uint64_t rejected_count() const { return rejected_count_; }

 private:
  WfcVkRenderTarget* GetOrCreate(std::unordered_map<uint64_t, WfcVkRenderTarget>& map,
                                 uint32_t base, uint32_t format, uint32_t pitch, bool depth);

  const rex::ui::vulkan::VulkanDevice* device_ = nullptr;
  std::unordered_map<uint64_t, WfcVkRenderTarget> colors_;
  std::unordered_map<uint64_t, WfcVkRenderTarget> depths_;
  uint64_t rejected_count_ = 0;
  std::string last_error_;
};

}  // namespace t3dotm::vkwfc
