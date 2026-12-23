// Minimal single-queue command recorder for the VulkanT3dotm renderer. One persistent command buffer
// (reset between recordings), one fence per submission. Owns no lock beyond the SDK queue lock.
#pragma once

#include <string>

#include <rex/ui/vulkan/api.h>

namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vk {

class T3dotmVkCommandRecorder {
 public:
  T3dotmVkCommandRecorder() = default;
  T3dotmVkCommandRecorder(const T3dotmVkCommandRecorder&) = delete;
  T3dotmVkCommandRecorder& operator=(const T3dotmVkCommandRecorder&) = delete;

  bool Initialize(const rex::ui::vulkan::VulkanDevice* device, std::string& error);
  void Shutdown();
  bool initialized() const { return device_ != nullptr; }

  // Resets the pool/command buffer and begins a one-time-submit recording.
  bool Begin(std::string& error);
  VkCommandBuffer command_buffer() const { return command_buffer_; }
  bool recording() const { return recording_; }

  // Ends, submits on the graphics queue, waits for the fence (so all resources may be destroyed
  // or reused afterwards), and returns to the idle state.
  bool SubmitAndWait(std::string& error);
  // Batch mode: Begin() on an already-recording buffer is a no-op and SubmitAndWait() leaves the
  // recording open (returns true). Flush() is the real end/submit/wait at a frame boundary.
  void SetBatchMode(bool enabled) { batch_mode_ = enabled; }
  bool batch_mode() const { return batch_mode_; }
  bool Flush(std::string& error);

 private:
  const rex::ui::vulkan::VulkanDevice* device_ = nullptr;
  VkCommandPool pool_ = VK_NULL_HANDLE;
  VkCommandBuffer command_buffer_ = VK_NULL_HANDLE;
  bool recording_ = false;
  bool batch_mode_ = false;
};

}  // namespace t3dotm::vk
