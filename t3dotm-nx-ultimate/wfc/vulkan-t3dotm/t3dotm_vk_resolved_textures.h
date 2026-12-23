// VulkanT3dotm resolved-texture table (the Vulkan counterpart of RenderDk's resueltas_ map).
// A resolved texture is identified by its guest address (RB_COPY_DEST_BASE + tile offset); it is
// a separate VkImage from the color/depth render targets and is what Presentar/draws sample.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "t3dotm_vk_image.h"

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vk {

struct T3dotmVkResolvedView {
  uint32_t swizzle = 0;
  bool rb_swap = false;
  VkImageView view = VK_NULL_HANDLE;
};

struct T3dotmVkResolvedTexture {
  T3dotmVkImage image;
  uint32_t base = 0;        // masked guest address (28 bits)
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t guest_format = 0;  // xenos::ColorFormat
  bool depth = false;
  bool written = false;      // has been written by a resolve (RenderDk::Resuelta::escrita)
  bool rb_swap = false;      // copy_dest_swap: R/B swapped on resolve
  // v142: RenderDk::PrepararTextura applies the fetch swizzle to resolved textures too:
  // VistaDe(*resuelta, swizzle, rb_swap ? kSwizzleBGRA : kSwizzleRGBA). Cache one extra view per
  // (swizzle, rb_swap) without destroying views that earlier recorded descriptors still use.
  std::vector<T3dotmVkResolvedView> views;
};

class T3dotmVkResolvedCache {
 public:
  T3dotmVkResolvedCache() = default;
  T3dotmVkResolvedCache(const T3dotmVkResolvedCache&) = delete;
  T3dotmVkResolvedCache& operator=(const T3dotmVkResolvedCache&) = delete;

  bool Initialize(const rex::ui::vulkan::VulkanDevice* device, std::string& error);
  void Shutdown();
  bool initialized() const { return device_ != nullptr; }

  T3dotmVkResolvedTexture* GetOrCreate(uint32_t base, uint32_t width, uint32_t height,
                                    uint32_t guest_format, bool rb_swap, bool depth);
  T3dotmVkResolvedTexture* Find(uint32_t base);
  const T3dotmVkResolvedTexture* Find(uint32_t base) const;
  VkImageView GetSwizzledView(T3dotmVkResolvedTexture& texture, uint32_t guest_swizzle,
                              std::string& error);
  size_t size() const { return textures_.size(); }
  const std::unordered_map<uint32_t, T3dotmVkResolvedTexture>& textures() const { return textures_; }
  const rex::ui::vulkan::VulkanDevice* device() const { return device_; }
  const std::string& last_error() const { return last_error_; }
  uint64_t rejected_count() const { return rejected_count_; }

 private:
  const rex::ui::vulkan::VulkanDevice* device_ = nullptr;
  std::unordered_map<uint32_t, T3dotmVkResolvedTexture> textures_;
  uint64_t rejected_count_ = 0;
  std::string last_error_;
};

}  // namespace t3dotm::vk
