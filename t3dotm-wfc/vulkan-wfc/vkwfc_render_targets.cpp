#include "vkwfc_render_targets.h"

#include <string>
#include <utility>

#include <rex/ui/vulkan/device.h>
#include <rex/logging.h>

#include "vkwfc_commands.h"
#include "vkwfc_descriptor_layout.h"
#include "vkwfc_formats.h"
#include "vkwfc_rt_ops.h"

namespace t3dotm::vkwfc {

bool WfcVkTargetCache::Initialize(const rex::ui::vulkan::VulkanDevice* device,
                                  std::string& error) {
  if (!device || device->device() == VK_NULL_HANDLE) {
    error = "WfcVkTargetCache: null VulkanDevice";
    return false;
  }
  device_ = device;
  colors_.reserve(128);
  depths_.reserve(64);
  return true;
}

void WfcVkTargetCache::Shutdown() {
  if (!device_) return;
  for (auto& entry : colors_) {
    DestroyWfcVkImage(device_, entry.second.image);
  }
  for (auto& entry : depths_) {
    DestroyWfcVkImage(device_, entry.second.image);
  }
  colors_.clear();
  depths_.clear();
  device_ = nullptr;
  rejected_count_ = 0;
  last_error_.clear();
}

WfcVkRenderTarget* WfcVkTargetCache::GetOrCreate(
    std::unordered_map<uint64_t, WfcVkRenderTarget>& map, uint32_t base, uint32_t format,
    uint32_t pitch, bool depth) {
  if (!device_ || !pitch) {
    ++rejected_count_;
    last_error_ = depth ? "depth target with zero pitch" : "color target with zero pitch";
    return nullptr;
  }
  const uint64_t key = WfcVkTargetKey(base, format, pitch);
  if (auto it = map.find(key); it != map.end()) return &it->second;

  const VkFormat vk_format =
      depth ? WfcVkDepthRenderTargetFormat() : WfcVkColorRenderTargetFormat(format);
  if (vk_format == VK_FORMAT_UNDEFINED) {
    ++rejected_count_;
    last_error_ = "unsupported render-target format " + std::to_string(format);
    return nullptr;
  }

  WfcVkRenderTarget target;
  target.key = key;
  target.base = base;
  target.format = format;
  target.pitch = pitch;
  target.height = WfcVkTargetHeight(pitch);
  target.depth = depth;

  WfcVkImageDesc desc;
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
  if (!CreateWfcVkImage(device_, desc, target.image, error)) {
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
    WfcVkCommandRecorder init_cmd;
    std::string init_error;
    bool initialized = init_cmd.Initialize(device_, init_error) && init_cmd.Begin(init_error);
    if (initialized) {
      if (depth) {
        VkClearDepthStencilValue clear{};
        clear.depth = 0.0f;
        clear.stencil = 0;
        WfcVkCmdClearDepthStencilRect(device_, init_cmd.command_buffer(), target.image, clear,
                                     0, 0, pitch, target.height);
      } else {
        VkClearColorValue clear{};
        WfcVkCmdClearColorRect(device_, init_cmd.command_buffer(), target.image, clear, 0, 0,
                               pitch, target.height);
      }
      initialized = init_cmd.SubmitAndWait(init_error);
    }
    init_cmd.Shutdown();
    if (!initialized) {
      DestroyWfcVkImage(device_, target.image);
      ++rejected_count_;
      last_error_ = "initial clear: " + init_error;
      return nullptr;
    }
    REXLOG_INFO("[vkwfc] target init clear {} base {:03X} fmt {} pitch {} {}x{}", depth ? "depth" : "color",
                base, format, pitch, pitch, target.height);
  }
  auto [it, added] = map.emplace(key, std::move(target));
  return added ? &it->second : nullptr;
}

WfcVkRenderTarget* WfcVkTargetCache::GetColorTarget(uint32_t base, uint32_t format,
                                                    uint32_t pitch) {
  return GetOrCreate(colors_, base, format, pitch, false);
}

WfcVkRenderTarget* WfcVkTargetCache::GetDepthTarget(uint32_t base, uint32_t format,
                                                    uint32_t pitch) {
  return GetOrCreate(depths_, base, format, pitch, true);
}

WfcVkRenderTarget* WfcVkTargetCache::FindDepthTarget(uint32_t base, uint32_t format,
                                                     uint32_t pitch) {
  auto it = depths_.find(WfcVkTargetKey(base, format, pitch));
  return it == depths_.end() ? nullptr : &it->second;
}

}  // namespace t3dotm::vkwfc
