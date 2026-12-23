#include "t3dotm_vk_resolved_textures.h"

#include <utility>

#include <rex/ui/vulkan/device.h>

#include "t3dotm_vk_formats.h"

namespace t3dotm::vk {
namespace {

constexpr uint16_t kSwizzleRGBA = (1 << 3) | (2 << 6) | (3 << 9);
constexpr uint16_t kSwizzleBGRA = (2 << 0) | (1 << 3) | (0 << 6) | (3 << 9);

VkComponentSwizzle HostChannel(uint32_t host) {
  switch (host & 7) {
    case 0: return VK_COMPONENT_SWIZZLE_R;
    case 1: return VK_COMPONENT_SWIZZLE_G;
    case 2: return VK_COMPONENT_SWIZZLE_B;
    case 3: return VK_COMPONENT_SWIZZLE_A;
    default: return VK_COMPONENT_SWIZZLE_IDENTITY;
  }
}

VkComponentMapping MakeSwizzle(uint32_t guest_swizzle, uint16_t host_swizzle) {
  VkComponentSwizzle out[4];
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t value = (guest_swizzle >> (i * 3)) & 7;
    if (value <= 3) {
      out[i] = HostChannel((host_swizzle >> (value * 3)) & 7);
    } else {
      out[i] = value == 4 ? VK_COMPONENT_SWIZZLE_ZERO : VK_COMPONENT_SWIZZLE_ONE;
    }
  }
  return VkComponentMapping{out[0], out[1], out[2], out[3]};
}

void DestroyResolvedViews(const rex::ui::vulkan::VulkanDevice* device,
                          T3dotmVkResolvedTexture& texture) {
  for (T3dotmVkResolvedView& view : texture.views) {
    if (view.view) device->functions().vkDestroyImageView(device->device(), view.view, nullptr);
  }
  texture.views.clear();
}

}  // namespace

bool T3dotmVkResolvedCache::Initialize(const rex::ui::vulkan::VulkanDevice* device,
                                    std::string& error) {
  if (!device || device->device() == VK_NULL_HANDLE) {
    error = "T3dotmVkResolvedCache: null VulkanDevice";
    return false;
  }
  device_ = device;
  textures_.reserve(64);
  return true;
}

void T3dotmVkResolvedCache::Shutdown() {
  if (!device_) return;
  for (auto& entry : textures_) {
    DestroyResolvedViews(device_, entry.second);
    DestroyT3dotmVkImage(device_, entry.second.image);
  }
  textures_.clear();
  device_ = nullptr;
  rejected_count_ = 0;
  last_error_.clear();
}

T3dotmVkResolvedTexture* T3dotmVkResolvedCache::GetOrCreate(uint32_t base, uint32_t width,
                                                      uint32_t height, uint32_t guest_format,
                                                      bool rb_swap, bool depth) {
  if (!device_ || !width || !height) {
    ++rejected_count_;
    last_error_ = "resolved texture with invalid size";
    return nullptr;
  }
  const VkFormat format = depth ? T3dotmVkDepthRenderTargetFormat()
                                : T3dotmVkColorResolvedFormat(guest_format);
  if (format == VK_FORMAT_UNDEFINED) {
    ++rejected_count_;
    last_error_ = "unsupported resolved texture format " + std::to_string(guest_format);
    return nullptr;
  }
  auto it = textures_.find(base);
  if (it != textures_.end()) {
    T3dotmVkResolvedTexture& existing = it->second;
    if (existing.image.alive && existing.width == width && existing.height == height &&
        existing.image.format == format) {
      existing.guest_format = guest_format;
      existing.rb_swap = rb_swap;
      return &existing;
    }
    DestroyResolvedViews(device_, existing);
    DestroyT3dotmVkImage(device_, existing.image);
    existing = T3dotmVkResolvedTexture{};
  }

  T3dotmVkImageDesc desc;
  desc.format = format;
  desc.extent = {width, height, 1};
  desc.image_type = VK_IMAGE_TYPE_2D;
  desc.view_type = VK_IMAGE_VIEW_TYPE_2D;
  desc.depth = depth;
  if (depth) {
    desc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  } else {
    desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  }
  T3dotmVkImage image;
  std::string error;
  if (!CreateT3dotmVkImage(device_, desc, image, error)) {
    ++rejected_count_;
    last_error_ = error;
    return nullptr;
  }
  T3dotmVkResolvedTexture resolved;
  resolved.image = image;
  resolved.base = base;
  resolved.width = width;
  resolved.height = height;
  resolved.guest_format = guest_format;
  resolved.depth = depth;
  resolved.rb_swap = rb_swap;
  if (it != textures_.end()) {
    it->second = std::move(resolved);
    return &it->second;
  }
  auto [inserted, added] = textures_.emplace(base, std::move(resolved));
  return added ? &inserted->second : nullptr;
}

T3dotmVkResolvedTexture* T3dotmVkResolvedCache::Find(uint32_t base) {
  auto it = textures_.find(base);
  return it == textures_.end() ? nullptr : &it->second;
}

const T3dotmVkResolvedTexture* T3dotmVkResolvedCache::Find(uint32_t base) const {
  auto it = textures_.find(base);
  return it == textures_.end() ? nullptr : &it->second;
}

VkImageView T3dotmVkResolvedCache::GetSwizzledView(T3dotmVkResolvedTexture& texture,
                                               uint32_t guest_swizzle, std::string& error) {
  if (!device_ || !texture.image.alive) return VK_NULL_HANDLE;
  const bool rb_swap = texture.rb_swap;
  if (guest_swizzle == kSwizzleRGBA && !rb_swap) return texture.image.view;
  for (const T3dotmVkResolvedView& cached : texture.views) {
    if (cached.swizzle == guest_swizzle && cached.rb_swap == rb_swap) return cached.view;
  }
  VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  info.image = texture.image.image;
  info.viewType = texture.image.view_type;
  info.format = texture.image.format;
  info.components = MakeSwizzle(guest_swizzle, rb_swap ? kSwizzleBGRA : kSwizzleRGBA);
  info.subresourceRange.aspectMask =
      texture.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  info.subresourceRange.levelCount = 1;
  info.subresourceRange.layerCount = 1;
  VkImageView view = VK_NULL_HANDLE;
  if (device_->functions().vkCreateImageView(device_->device(), &info, nullptr, &view) !=
      VK_SUCCESS) {
    error = "T3dotmVkResolvedCache: vkCreateImageView(swizzled)";
    return VK_NULL_HANDLE;
  }
  texture.views.push_back(T3dotmVkResolvedView{guest_swizzle, rb_swap, view});
  return view;
}

}  // namespace t3dotm::vk
