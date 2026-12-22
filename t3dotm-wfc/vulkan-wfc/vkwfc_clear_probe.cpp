#include "vkwfc_clear_probe.h"

#include <cstdint>
#include <string>

#include <rex/ui/vulkan/device.h>

#include "vkwfc_commands.h"
#include "vkwfc_image.h"
#include "vkwfc_readback.h"
#include "vkwfc_render_targets.h"
#include "vkwfc_rt_ops.h"

namespace t3dotm::vkwfc {

bool RunVulkanWfcClearProbe(const rex::ui::vulkan::VulkanDevice* device, std::string& report) {
  report.clear();
  if (!device) {
    report = "null device";
    return false;
  }
  WfcVkTargetCache targets;
  std::string error;
  if (!targets.Initialize(device, error)) {
    report = "target cache init: " + error;
    return false;
  }
  auto* target = targets.GetColorTarget(0x13, 6, 64);  // 64x720 RGBA8 unorm, new target key path
  if (!target) {
    report = "color target (" + targets.last_error() + ")";
    targets.Shutdown();
    return false;
  }
  WfcVkCommandRecorder recorder;
  if (!recorder.Initialize(device, error)) {
    report = "recorder init: " + error;
    targets.Shutdown();
    return false;
  }
  WfcVkReadbackBuffer readback;
  const VkDeviceSize bytes = VkDeviceSize(64) * 720 * 4;
  if (!CreateWfcVkReadbackBuffer(device, bytes, readback, error)) {
    report = "readback init: " + error;
    recorder.Shutdown();
    targets.Shutdown();
    return false;
  }

  bool passed = false;
  if (!recorder.Begin(error)) {
    report = "begin: " + error;
  } else {
    VkClearColorValue zero{};
    VkClearColorValue red{};
    red.float32[0] = 1.0f;
    red.float32[3] = 1.0f;
    WfcVkCmdClearColorImage(device, recorder.command_buffer(), target->image, zero);
    WfcVkCmdClearColorRect(device, recorder.command_buffer(), target->image, red, 8, 8, 16, 16);
    WfcVkCmdCopyImageToReadback(device, recorder.command_buffer(), target->image, bytes,
                                readback.buffer);
    if (!recorder.SubmitAndWait(error)) {
      report = "submit: " + error;
    } else {
      const auto* pixels = static_cast<const uint8_t*>(readback.mapped);
      const auto at = [pixels](uint32_t x, uint32_t y) {
        return pixels + (size_t(y) * 64 + x) * 4;
      };
      const auto* center = at(16, 16);
      const auto* outside = at(0, 0);
      const auto* right_edge = at(24, 16);
      report = "center " + std::to_string(center[0]) + "," + std::to_string(center[1]) + "," +
               std::to_string(center[2]) + "," + std::to_string(center[3]) + " outside " +
               std::to_string(outside[0]) + "," + std::to_string(outside[1]) + "," +
               std::to_string(outside[2]) + "," + std::to_string(outside[3]) + " right_edge " +
               std::to_string(right_edge[0]) + "," + std::to_string(right_edge[1]) + "," +
               std::to_string(right_edge[2]) + "," + std::to_string(right_edge[3]);
      passed = center[0] == 255 && center[1] == 0 && center[2] == 0 && center[3] == 255 &&
               outside[0] == 0 && outside[1] == 0 && outside[2] == 0 && outside[3] == 0 &&
               right_edge[0] == 0 && right_edge[1] == 0 && right_edge[2] == 0 && right_edge[3] == 0;
    }
  }

  DestroyWfcVkReadbackBuffer(device, readback);
  recorder.Shutdown();
  targets.Shutdown();
  return passed;
}

}  // namespace t3dotm::vkwfc
