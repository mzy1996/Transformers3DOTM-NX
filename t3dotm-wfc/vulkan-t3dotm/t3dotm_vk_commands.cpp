#include "t3dotm_vk_commands.h"

#include <cstdint>

#include <rex/ui/vulkan/device.h>

namespace t3dotm::vk {
namespace {

std::string StepText(const char* step, VkResult result) {
  return std::string(step) + " (VkResult " + std::to_string(static_cast<int>(result)) + ")";
}

}  // namespace

bool T3dotmVkCommandRecorder::Initialize(const rex::ui::vulkan::VulkanDevice* device,
                                      std::string& error) {
  if (device_ != nullptr) return true;
  if (!device || device->device() == VK_NULL_HANDLE) {
    error = "T3dotmVkCommandRecorder: null VulkanDevice";
    return false;
  }
  device_ = device;
  const auto& fn = device_->functions();
  VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  pool_info.queueFamilyIndex = device_->queue_family_graphics_compute();
  VkResult vr = fn.vkCreateCommandPool(device_->device(), &pool_info, nullptr, &pool_);
  if (vr != VK_SUCCESS) {
    device_ = nullptr;
    error = StepText("vkCreateCommandPool", vr);
    return false;
  }
  VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  alloc.commandPool = pool_;
  alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  alloc.commandBufferCount = 1;
  vr = fn.vkAllocateCommandBuffers(device_->device(), &alloc, &command_buffer_);
  if (vr != VK_SUCCESS) {
    fn.vkDestroyCommandPool(device_->device(), pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
    device_ = nullptr;
    error = StepText("vkAllocateCommandBuffers", vr);
    return false;
  }
  recording_ = false;
  return true;
}

void T3dotmVkCommandRecorder::Shutdown() {
  if (!device_) return;
  const auto& fn = device_->functions();
  if (pool_) fn.vkDestroyCommandPool(device_->device(), pool_, nullptr);
  pool_ = VK_NULL_HANDLE;
  command_buffer_ = VK_NULL_HANDLE;
  recording_ = false;
  device_ = nullptr;
}

bool T3dotmVkCommandRecorder::Begin(std::string& error) {
  if (!device_) {
    error = "T3dotmVkCommandRecorder::Begin: not initialized";
    return false;
  }
  if (recording_) {
    if (batch_mode_) return true;  // keep recording into the same frame command buffer
    error = "T3dotmVkCommandRecorder::Begin: already recording";
    return false;
  }
  const auto& fn = device_->functions();
  VkResult vr = fn.vkResetCommandPool(device_->device(), pool_, 0);
  if (vr != VK_SUCCESS) {
    error = StepText("vkResetCommandPool", vr);
    return false;
  }
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vr = fn.vkBeginCommandBuffer(command_buffer_, &begin);
  if (vr != VK_SUCCESS) {
    error = StepText("vkBeginCommandBuffer", vr);
    return false;
  }
  recording_ = true;
  return true;
}

bool T3dotmVkCommandRecorder::SubmitAndWait(std::string& error) {
  if (!device_ || !recording_) {
    error = "T3dotmVkCommandRecorder::SubmitAndWait: not recording";
    return false;
  }
  if (batch_mode_) return true;  // deferred until Flush() at the frame boundary
  const auto& fn = device_->functions();
  VkResult vr = fn.vkEndCommandBuffer(command_buffer_);
  recording_ = false;
  if (vr != VK_SUCCESS) {
    error = StepText("vkEndCommandBuffer", vr);
    return false;
  }
  VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  VkFence fence = VK_NULL_HANDLE;
  vr = fn.vkCreateFence(device_->device(), &fence_info, nullptr, &fence);
  if (vr != VK_SUCCESS) {
    error = StepText("vkCreateFence", vr);
    return false;
  }
  {
    auto queue = device_->AcquireQueue(device_->queue_family_graphics_compute(), 0);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command_buffer_;
    vr = fn.vkQueueSubmit(queue.queue(), 1, &submit, fence);
    if (vr == VK_SUCCESS) vr = fn.vkWaitForFences(device_->device(), 1, &fence, VK_TRUE, UINT64_MAX);
  }
  fn.vkDestroyFence(device_->device(), fence, nullptr);
  if (vr != VK_SUCCESS) {
    error = StepText("vkQueueSubmit/vkWaitForFences", vr);
    return false;
  }
  return true;
}

bool T3dotmVkCommandRecorder::Flush(std::string& error) {
  if (!device_) {
    error = "T3dotmVkCommandRecorder::Flush: not initialized";
    return false;
  }
  if (!recording_) return true;
  const bool old_batch = batch_mode_;
  batch_mode_ = false;
  const bool ok = SubmitAndWait(error);
  batch_mode_ = old_batch;
  return ok;
}

}  // namespace t3dotm::vk
