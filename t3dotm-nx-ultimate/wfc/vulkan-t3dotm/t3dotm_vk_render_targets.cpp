#include "t3dotm_vk_render_targets.h"

#include <string>
#include <utility>

#include <rex/ui/vulkan/device.h>
#include <rex/logging.h>

#include "t3dotm_vk_commands.h"
#include "t3dotm_vk_descriptor_layout.h"
#include "t3dotm_vk_formats.h"
#include "t3dotm_vk_rt_ops.h"

namespace t3dotm::vk {

bool T3dotmVkTargetCache::Initialize(const rex::ui::vulkan::VulkanDevice* device,
                                  std::string& error) {
  if (!device || device->device() == VK_NULL_HANDLE) {
    error = "T3dotmVkTargetCache: null VulkanDevice";
    return false;
  }
  device_ = device;
  colors_.reserve(128);
  depths_.reserve(64);
  return true;
}

void T3dotmVkTargetCache::Shutdown() {
  if (!device_) return;
  for (auto& entry : colors_) {
    DestroyT3dotmVkImage(device_, entry.second.image);
  }
  for (auto& entry : depths_) {
    DestroyT3dotmVkImage(device_, entry.second.image);
  }
  colors_.clear();
  depths_.clear();
  device_ = nullptr;
  rejected_count_ = 0;
  last_error_.clear();
}

T3dotmVkRenderTarget* T3dotmVkTargetCache::GetOrCreate(
    std::unordered_map<uint64_t, T3dotmVkRenderTarget>& map, uint32_t base, uint32_t format,
    uint32_t pitch, bool depth) {
  if (!device_ || !pitch) {
    ++rejected_count_;
    last_error_ = depth ? "depth target with zero pitch" : "color target with zero pitch";
    return nullptr;
  }
  const uint64_t key = T3dotmVkTargetKey(base, format, pitch);
  if (auto it = map.find(key); it != map.end()) return &it->second;

  const VkFormat vk_format =
      depth ? T3dotmVkDepthRenderTargetFormat() : T3dotmVkColorRenderTargetFormat(format);
  if (vk_format == VK_FORMAT_UNDEFINED) {
    ++rejected_count_;
    last_error_ = "unsupported render-target format " + std::to_string(format);
    return nullptr;
  }

  T3dotmVkRenderTarget target;
  target.key = key;
  target.base = base;
  target.format = format;
  target.pitch = pitch;
  target.height = T3dotmVkTargetHeight(pitch);
  target.depth = depth;

  T3dotmVkImageDesc desc;
  desc.format = vk_format;
  desc.extent = {pitch, target.height, 1};
  desc.mip_levels = 1;
  desc.array_layers = 1;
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

  std::string error;
  if (!CreateT3dotmVkImage(device_, desc, target.image, error)) {
    ++rejected_count_;
    last_error_ = error;
    return nullptr;
  }
  // v153: deko RenderDk::PrepararDestino (destinos.cpp:742) clears EVERY newly created render
  // target: colours to 0 and depth to 0.0 (reversed-Z: this game never issues a depth clear via
  // RB_COPY_CONTROL and tests GreaterEqual, so an uninitialized depth buffer rejects fragments).
  // Our target cache previously created VkImages without any initialization. Clear it here in a
  // one-shot command buffer; we are on the render thread, and any already-recording batch simply
  // remains unsubmitted until later (queue submission order still puts this init clear first).
  {
    T3dotmVkCommandRecorder init_cmd;
    std::string init_error;
    bool initialized = init_cmd.Initialize(device_, init_error) && init_cmd.Begin(init_error);
    if (initialized) {
      if (depth) {
        VkClearDepthStencilValue clear{};
        clear.depth = 0.0f;
        clear.stencil = 0;
        T3dotmVkCmdClearDepthStencilRect(device_, init_cmd.command_buffer(), target.image, clear,
                                     0, 0, pitch, target.height);
      } else {
        VkClearColorValue clear{};
        T3dotmVkCmdClearColorRect(device_, init_cmd.command_buffer(), target.image, clear, 0, 0,
                               pitch, target.height);
      }
      initialized = init_cmd.SubmitAndWait(init_error);
    }
    init_cmd.Shutdown();
    if (!initialized) {
      DestroyT3dotmVkImage(device_, target.image);
      ++rejected_count_;
      last_error_ = "initial clear: " + init_error;
      return nullptr;
    }
    REXLOG_INFO("[t3dotm_vk] target init clear {} base {:03X} fmt {} pitch {} {}x{}", depth ? "depth" : "color",
                base, format, pitch, pitch, target.height);
  }
  auto [it, added] = map.emplace(key, std::move(target));
  return added ? &it->second : nullptr;
}

T3dotmVkRenderTarget* T3dotmVkTargetCache::GetColorTarget(uint32_t base, uint32_t format,
                                                    uint32_t pitch) {
  return GetOrCreate(colors_, base, format, pitch, false);
}

T3dotmVkRenderTarget* T3dotmVkTargetCache::GetDepthTarget(uint32_t base, uint32_t format,
                                                    uint32_t pitch) {
  return GetOrCreate(depths_, base, format, pitch, true);
}

T3dotmVkRenderTarget* T3dotmVkTargetCache::FindDepthTarget(uint32_t base, uint32_t format,
                                                     uint32_t pitch) {
  auto it = depths_.find(T3dotmVkTargetKey(base, format, pitch));
  return it == depths_.end() ? nullptr : &it->second;
}

}  // namespace t3dotm::vk
