// VulkanT3dotm texture cache: un-mipmapped 2D/3D T3DOTM texture path.
// The guest 2D texture in a fetch constant is untiled on the CPU, endian-swapped like RenderDk,
// uploaded once to a sampled VkImage and exposed through a fetch-swizzled view. Unsupported
// formats/dimensions simply return nullptr; the caller keeps its 1x1 white dummy for those.
#pragma once

#include <array>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <rex/ui/vulkan/api.h>

#include "t3dotm_vk_buffer.h"
#include "t3dotm_vk_image.h"

namespace rex::memory {
class Memory;
}
namespace rex::ui::vulkan {
class VulkanDevice;
}

namespace t3dotm::vk {

class T3dotmVkCommandRecorder;

class T3dotmVkTextureCache {
 public:
  T3dotmVkTextureCache() = default;
  T3dotmVkTextureCache(const T3dotmVkTextureCache&) = delete;
  T3dotmVkTextureCache& operator=(const T3dotmVkTextureCache&) = delete;

  void Initialize(const rex::ui::vulkan::VulkanDevice* device, rex::memory::Memory* memory);
  void Shutdown();
  bool initialized() const { return device_ != nullptr; }

  // Returns nullptr when this fetch is not a supported 2D texture. On a miss the first use
  // records the untiled upload (transition + vkCmdCopyBufferToImage + transition) into the
  // current T3dotmVkCommandRecorder recording. The cache owns image+staging until Shutdown.
  VkImageView GetOrCreateView(const uint32_t* fetch, T3dotmVkCommandRecorder* commands,
                              std::string& error, uint16_t shader_type = 0);
  // Sampler decoded from the fetch constant's filter/addressing/LOD fields (RenderDk::SamplerDe).
  // Returns VK_NULL_HANDLE if creation fails; the caller keeps its default nearest/clamp sampler.
  VkSampler GetSamplerForFetch(const uint32_t* fetch);
  void AdvanceFrame() { ++frame_; }
  void RecycleRetired();

  size_t texture_count() const { return entries_.size(); }

 private:
  using Key = std::array<uint32_t, 6>;
  struct Entry {
    T3dotmVkImage image;
    T3dotmVkHostBuffer staging;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t depth = 1;
    uint64_t source_hash = 0;
    uint64_t checked_frame = UINT64_MAX;
    uint64_t bytes = 0;
  };

  void Fail(const Key& key, const std::string& why);
  // v155: the cache used to hard-stop at 256 entries and hand out the dummy texture for every
  // later fetch (exactly when the first real cutscene textures were requested). Keep the working
  // set alive and evict least-recently-used entries that have not been touched in the current
  // frame instead; their last use was in an already waited frame, and they are destroyed after
  // the next frame flush.
  void EvictLeastRecentlyUsed();

  const rex::ui::vulkan::VulkanDevice* device_ = nullptr;
  rex::memory::Memory* memory_ = nullptr;
  std::map<Key, std::unique_ptr<Entry>> entries_;
  std::map<uint32_t, VkSampler> samplers_;
  std::set<Key> failed_;
  std::vector<std::unique_ptr<Entry>> retired_;
  uint64_t frame_ = 0;
  uint32_t updates_ = 0;
  uint32_t warnings_ = 0;
  uint64_t texture_bytes_ = 0;
  uint64_t evictions_ = 0;
};

}  // namespace t3dotm::vk
