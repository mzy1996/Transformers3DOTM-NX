// VulkanT3dotm render-target table. Mirrors RenderDk::DestinoColor / DestinoProfundidad:
// one VkImage per key (base << 20 | format << 16 | pitch), height from T3dotmVkTargetHeight.
// Kept separate from image-transition / draw logic so the target table can be unit-compiled and
// later used by Copiar, Dibujar and Presentar without deko3d types.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

#include "t3dotm_vk_image.h"

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vk {

struct T3dotmVkRenderTarget {
  T3dotmVkImage image;
  uint64_t key = 0;
  uint32_t base = 0;
  uint32_t format = 0;
  uint32_t pitch = 0;
  uint32_t height = 0;
  bool depth = false;
};

class T3dotmVkTargetCache {
 public:
  T3dotmVkTargetCache() = default;
  T3dotmVkTargetCache(const T3dotmVkTargetCache&) = delete;
  T3dotmVkTargetCache& operator=(const T3dotmVkTargetCache&) = delete;

  bool Initialize(const rex::ui::vulkan::VulkanDevice* device, std::string& error);
  bool initialized() const { return device_ != nullptr; }
  void Shutdown();

  // Returns the existing target for the key or creates one. nullptr when the format is not
  // supported (the caller rejects the operation, like RenderDk's Rechazar paths).
  T3dotmVkRenderTarget* GetColorTarget(uint32_t base, uint32_t format, uint32_t pitch);
  T3dotmVkRenderTarget* GetDepthTarget(uint32_t base, uint32_t format, uint32_t pitch);
  // v177: lookup without creating; used by the end-of-frame depth reset.
  T3dotmVkRenderTarget* FindDepthTarget(uint32_t base, uint32_t format, uint32_t pitch);

  size_t color_target_count() const { return colors_.size(); }
  size_t depth_target_count() const { return depths_.size(); }
  const std::unordered_map<uint64_t, T3dotmVkRenderTarget>& colors() const { return colors_; }
  const std::unordered_map<uint64_t, T3dotmVkRenderTarget>& depths() const { return depths_; }
  const rex::ui::vulkan::VulkanDevice* device() const { return device_; }
  const std::string& last_error() const { return last_error_; }

  // Host-side diagnostics for the rejected-format case; matches RenderDk's cause ranges roughly.
  uint64_t rejected_count() const { return rejected_count_; }

 private:
  T3dotmVkRenderTarget* GetOrCreate(std::unordered_map<uint64_t, T3dotmVkRenderTarget>& map,
                                 uint32_t base, uint32_t format, uint32_t pitch, bool depth);

  const rex::ui::vulkan::VulkanDevice* device_ = nullptr;
  std::unordered_map<uint64_t, T3dotmVkRenderTarget> colors_;
  std::unordered_map<uint64_t, T3dotmVkRenderTarget> depths_;
  uint64_t rejected_count_ = 0;
  std::string last_error_;
};

}  // namespace t3dotm::vk
