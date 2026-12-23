#include "t3dotm_vk_texture_cache.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include <rex/graphics/xenos.h>
#include <rex/logging.h>
#include <rex/memory.h>
#include <rex/ui/vulkan/device.h>
#include <rex/x360/xenos.h>

#include "t3dotm_vk_commands.h"
#include "t3dotm_vk_rt_ops.h"

namespace t3dotm::vk {
namespace {

namespace gx = rex::graphics::xenos;

constexpr uint16_t kSwizzleRRRR = 0;
constexpr uint16_t kSwizzleRGGG = (1 << 3) | (1 << 6) | (1 << 9);
constexpr uint16_t kSwizzleRGBA = (1 << 3) | (2 << 6) | (3 << 9);

struct TextureFormatInfo {
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t block = 1;  // texels per block side
  uint32_t bytes = 0;  // bytes per block
  uint32_t order_unit = 0;  // 0/2/4 for CambiarOrdenBytes
  uint16_t host_swizzle = kSwizzleRGBA;
};

TextureFormatInfo FormatFor(uint32_t formato) {
  using T = TextureFormatInfo;
  switch (formato) {
    case 2: case 8: return {VK_FORMAT_R8_UNORM, 1, 1, 0, kSwizzleRRRR};
    case 10: return {VK_FORMAT_R8G8_UNORM, 1, 2, 2, kSwizzleRGGG};
    case 6: case 50: return {VK_FORMAT_R8G8B8A8_UNORM, 1, 4, 4, kSwizzleRGBA};
    case 7: case 54: return {VK_FORMAT_A2B10G10R10_UNORM_PACK32, 1, 4, 4, kSwizzleRGBA};
    case 18: case 51: return {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 4, 8, 2, kSwizzleRGBA};
    case 19: case 52: return {VK_FORMAT_BC2_UNORM_BLOCK, 4, 16, 2, kSwizzleRGBA};
    case 20: case 53: return {VK_FORMAT_BC3_UNORM_BLOCK, 4, 16, 2, kSwizzleRGBA};
    case 49: return {VK_FORMAT_BC5_UNORM_BLOCK, 4, 16, 2, kSwizzleRGGG};
    case 59: return {VK_FORMAT_BC4_UNORM_BLOCK, 4, 8, 2, kSwizzleRRRR};
    case 24: return {VK_FORMAT_R16_UNORM, 1, 2, 2, kSwizzleRRRR};
    case 25: return {VK_FORMAT_R16G16_UNORM, 1, 4, 2, kSwizzleRGGG};
    case 26: return {VK_FORMAT_R16G16B16A16_UNORM, 1, 8, 2, kSwizzleRGBA};
    case 30: return {VK_FORMAT_R16_SFLOAT, 1, 2, 2, kSwizzleRRRR};
    case 31: return {VK_FORMAT_R16G16_SFLOAT, 1, 4, 2, kSwizzleRGGG};
    case 32: return {VK_FORMAT_R16G16B16A16_SFLOAT, 1, 8, 2, kSwizzleRGBA};
    case 36: return {VK_FORMAT_R32_SFLOAT, 1, 4, 4, kSwizzleRRRR};
    case 37: return {VK_FORMAT_R32G32_SFLOAT, 1, 8, 4, kSwizzleRGGG};
    case 38: return {VK_FORMAT_R32G32B32A32_SFLOAT, 1, 16, 4, kSwizzleRGBA};
    default: return {};
  }
}

uint32_t Log2Bytes(uint32_t bytes) {
  return bytes >= 16 ? 4 : bytes >= 8 ? 3 : bytes >= 4 ? 2 : bytes >= 2 ? 1 : 0;
}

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

bool HashSource(const uint8_t* guest, uint32_t base, uint32_t blocks_x, uint32_t blocks_y,
                uint32_t bytes, uint32_t pitch_blocks, uint32_t log2, bool tiled,
                uint64_t& out) {
  uint64_t hash = 1469598103934665603ull;
  const auto mix = [&](const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
      hash ^= p[i];
      hash *= 1099511628211ull;
    }
  };
  const uint64_t limit = uint64_t(rex::x360::kMemoriaFisica) - base;
  if (!tiled) {
    const uint64_t row_bytes = uint64_t(std::max(pitch_blocks, blocks_x)) * bytes;
    for (uint32_t y = 0; y < blocks_y; ++y) {
      const uint64_t row = uint64_t(y) * row_bytes;
      if (row + uint64_t(blocks_x) * bytes > limit) return false;
      mix(guest + row, size_t(blocks_x) * bytes);
    }
  } else {
    for (uint32_t y = 0; y < blocks_y; ++y) {
      for (uint32_t x = 0; x < blocks_x; ++x) {
        const int32_t raw =
            rex::x360::DesplazamientoMosaico2D(int32_t(x), int32_t(y), pitch_blocks, log2);
        if (raw < 0 || uint64_t(raw) + bytes > limit) return false;
        mix(guest + raw, bytes);
      }
    }
  }
  out = hash;
  return true;
}

uint64_t HashBuffer(const uint8_t* p, size_t n) {
  uint64_t hash = 1469598103934665603ull;
  for (size_t i = 0; i < n; ++i) {
    hash ^= p[i];
    hash *= 1099511628211ull;
  }
  return hash;
}

}  // namespace

void T3dotmVkTextureCache::Initialize(const rex::ui::vulkan::VulkanDevice* device,
                                   rex::memory::Memory* memory) {
  device_ = device;
  memory_ = memory;
}

void T3dotmVkTextureCache::Shutdown() {
  for (auto& pair : entries_) {
    DestroyT3dotmVkHostBuffer(device_, pair.second->staging);
    DestroyT3dotmVkImage(device_, pair.second->image);
  }
  entries_.clear();
  for (auto& entry : retired_) {
    DestroyT3dotmVkHostBuffer(device_, entry->staging);
    DestroyT3dotmVkImage(device_, entry->image);
  }
  retired_.clear();
  for (auto& pair : samplers_) {
    device_->functions().vkDestroySampler(device_->device(), pair.second, nullptr);
  }
  samplers_.clear();
  failed_.clear();
  device_ = nullptr;
  memory_ = nullptr;
}

void T3dotmVkTextureCache::RecycleRetired() {
  if (!device_) {
    retired_.clear();
    return;
  }
  for (auto& entry : retired_) {
    DestroyT3dotmVkHostBuffer(device_, entry->staging);
    DestroyT3dotmVkImage(device_, entry->image);
  }
  retired_.clear();
}

void T3dotmVkTextureCache::EvictLeastRecentlyUsed() {
  static constexpr size_t kMaxEntries = 4096;
  static constexpr uint64_t kMaxBytes = 256ull << 20;
  while (entries_.size() >= kMaxEntries || texture_bytes_ >= kMaxBytes) {
    auto victim = entries_.end();
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
      // Never touch anything that a draw/descriptor of the current frame has already used: the
      // current command buffer has not been submitted yet. Entries last touched in an earlier
      // frame were already waited at Presentar and are safe to recycle.
      if (it->second->checked_frame == frame_) continue;
      if (victim == entries_.end() || it->second->checked_frame < victim->second->checked_frame) {
        victim = it;
      }
    }
    if (victim == entries_.end()) break;  // entire cache is in active use this frame
    texture_bytes_ -= victim->second->bytes;
    retired_.push_back(std::move(victim->second));
    entries_.erase(victim);
    ++evictions_;
    if (evictions_ <= 8 || (evictions_ % 256) == 0) {
      REXLOG_INFO("[t3dotm_vk] textura: LRU evict {} (entries {} bytes {} MB retired {})", evictions_,
                  entries_.size(), texture_bytes_ >> 20, retired_.size());
    }
  }
}

void T3dotmVkTextureCache::Fail(const Key& key, const std::string& why) {
  failed_.insert(key);
  if (warnings_++ < 8) {
    REXLOG_WARN("[t3dotm_vk] textura: {} (formato {} {})", why, key[1] & 0x3F,
                (key[0] >> 31) & 1 ? "mosaico" : "lineal");
  }
}

VkImageView T3dotmVkTextureCache::GetOrCreateView(const uint32_t* fetch, T3dotmVkCommandRecorder* commands,
                                               std::string& error, uint16_t shader_type) {
  if (!device_ || !memory_ || !commands || !fetch) return nullptr;
  Key key{};
  std::memcpy(key.data(), fetch, sizeof(key));
  if ((fetch[0] & 0x3) != uint32_t(gx::FetchConstantType::kTexture)) return nullptr;
  const uint32_t dimension = (fetch[5] >> 9) & 0x3;
  // D3DXPARAMETER_TYPE: Texture3D=8 / Sampler3D=13. RenderDk::PrepararTextura (texturas.cpp
  // 431-434) never hands a 3D image to a 2D sampler or a 2D image to a 3D sampler; v173's first
  // attempt returned every volume fetch as a 3D view, including a startup fetch whose shader
  // declared Texture2D, and NVK black-screened immediately. Keep the fetch/shader type check.
  const bool shader_volume = shader_type == 8 || shader_type == 13;
  const bool shader_cube = shader_type == 9 || shader_type == 14;
  const bool fetch_cube = dimension == uint32_t(gx::DataDimension::kCube);
  if ((dimension == uint32_t(gx::DataDimension::k3D)) != shader_volume ||
      fetch_cube != shader_cube) {
    static uint32_t mismatch_logs = 0;
    if (mismatch_logs++ < 8) {
      REXLOG_INFO("[t3dotm_vk] v173 texture/sampler dimension mismatch: fetch dim {} shader tipo {} "
                  "-> dummy", dimension, shader_type);
    }
    return nullptr;
  }
  const bool volume = dimension == uint32_t(gx::DataDimension::k3D);
  if (dimension != uint32_t(gx::DataDimension::k2DOrStacked) && !volume) return nullptr;
  const TextureFormatInfo tf = FormatFor(fetch[1] & 0x3F);
  if (!tf.bytes) return nullptr;
  // v173 / UE3 color-grading LUT: EFD0's S1 is a Texture3D (deko texturas.cpp:461-467:
  // 11-bit width, 11-bit height, 10-bit depth; base level only). v172 rejected every fetch
  // whose dimension was not k2DOrStacked, so that sampler received the 1x1 dummy texture
  // and the final composite sampled zero except at the clamp boundary. Read the real volume.
  const uint32_t width = volume ? (fetch[2] & 0x7FF) + 1 : (fetch[2] & 0x1FFF) + 1;
  const uint32_t height = volume ? ((fetch[2] >> 11) & 0x7FF) + 1
                                : ((fetch[2] >> 13) & 0x1FFF) + 1;
  const uint32_t depth = volume ? ((fetch[2] >> 22) & 0x3FF) + 1 : 1;
  const uint32_t base = ((fetch[1] >> 12) << 12) & 0x1FFFFFFF;
  if (!base || !width || !height) return nullptr;
  const bool tiled = (fetch[0] >> 31) & 0x1;
  const uint32_t block = tf.block;
  if (volume && block > 1) return nullptr;  // compressed 3D is not a valid volume fetch
  const uint32_t blocks_x = (width + block - 1) / block;
  const uint32_t blocks_y = (height + block - 1) / block;
  const uint32_t host_width = block > 1 ? (width + 3) & ~uint32_t(3) : width;
  const uint32_t host_height = block > 1 ? (height + 3) & ~uint32_t(3) : height;
  if (!blocks_x || !blocks_y || host_width > 16384 || host_height > 16384 || depth > 1024) {
    return nullptr;
  }
  const uint32_t pitch_blocks =
      std::max<uint32_t>((((fetch[0] >> 22) & 0x1FF) << 5) / block, 1);
  const uint32_t log2 = Log2Bytes(tf.bytes);
  const uint8_t* guest = memory_->TranslatePhysical(base);
  if (!guest) {
    Fail(key, "base de invitado no mapeada");
    auto old = entries_.find(key);
    return old == entries_.end() ? nullptr : old->second->image.view;
  }

  auto existing = entries_.find(key);
  if (existing != entries_.end()) {
    Entry* old = existing->second.get();
    if (old->checked_frame == frame_) return old->image.view;
    old->checked_frame = frame_;
    if (!volume) {
      uint64_t new_hash = 0;
      if (!HashSource(guest, base, blocks_x, blocks_y, tf.bytes, pitch_blocks, log2, tiled,
                      new_hash)) {
        return old->image.view;
      }
      if (new_hash == old->source_hash) return old->image.view;
    }
    // The guest content changed (2D), or it is a volume that must be untiled before its
    // contents can be fingerprinted: fall through to build/update.
  } else {
    if (failed_.count(key)) return nullptr;
    EvictLeastRecentlyUsed();
    if (entries_.size() >= 4096) {
      if (warnings_++ < 8) REXLOG_WARN("[t3dotm_vk] textura: cache llena (4096 activas) - se usa dummy");
      return nullptr;
    }
  }

  uint64_t source_hash = 0;
  if (!volume) {
    if (!HashSource(guest, base, blocks_x, blocks_y, tf.bytes, pitch_blocks, log2, tiled,
                    source_hash)) {
      Fail(key, "fuente fuera del invitado");
      return existing == entries_.end() ? nullptr : existing->second->image.view;
    }
  }
  const size_t data_size = size_t(blocks_x) * blocks_y * (volume ? depth : 1) * tf.bytes;
  std::vector<uint8_t> data(data_size, 0);
  if (volume) {
    // Port of RenderDk::LeerVolumen (deko texturas.cpp:380-410): slices are separated by
    // ((pitch_blocks+31)&~31)*bytes * ((blocks_y+31)&~31); tiled volumes use the 3D
    // micro-tile address. Base level only (UE3's color-grading LUT is uncompressed).
    const uint64_t limit = uint64_t(rex::x360::kMemoriaFisica) - base;
    const uint64_t row_bytes = uint64_t((pitch_blocks + 31) & ~uint32_t(31)) * tf.bytes;
    const uint64_t slice_bytes = row_bytes * ((blocks_y + 31) & ~uint32_t(31));
    bool volume_ok = true;
    for (uint32_t z = 0; z < depth && volume_ok; ++z) {
      for (uint32_t y = 0; y < blocks_y && volume_ok; ++y) {
        for (uint32_t x = 0; x < blocks_x; ++x) {
          uint64_t offset = 0;
          if (tiled) {
            const int32_t raw = rex::x360::DesplazamientoMosaico3D(
                int32_t(x), int32_t(y), int32_t(z), pitch_blocks, blocks_y, log2);
            if (raw < 0) {
              volume_ok = false;
              break;
            }
            offset = uint64_t(raw);
          } else {
            offset = uint64_t(z) * slice_bytes + uint64_t(y) * row_bytes + uint64_t(x) * tf.bytes;
          }
          if (offset + tf.bytes > limit) {
            volume_ok = false;
            break;
          }
          std::memcpy(data.data() +
                          ((size_t(z) * blocks_y + y) * blocks_x + x) * tf.bytes,
                      guest + offset, tf.bytes);
        }
      }
    }
    if (!volume_ok) {
      Fail(key, "volumen fuera del invitado");
      return existing == entries_.end() ? nullptr : existing->second->image.view;
    }
    source_hash = HashBuffer(data.data(), data.size());
    if (existing != entries_.end()) {
      Entry* old = existing->second.get();
      if (old->image.alive && old->depth == depth && old->width == host_width &&
          old->height == host_height && old->source_hash == source_hash) {
        return old->image.view;
      }
    }
  } else if (!tiled) {
    const uint64_t row_bytes = uint64_t(std::max(pitch_blocks, blocks_x)) * tf.bytes;
    for (uint32_t y = 0; y < blocks_y; ++y) {
      const uint64_t row = uint64_t(y) * row_bytes;
      std::memcpy(data.data() + size_t(y) * blocks_x * tf.bytes, guest + row,
                  size_t(blocks_x) * tf.bytes);
    }
  } else {
    for (uint32_t y = 0; y < blocks_y; ++y) {
      for (uint32_t x = 0; x < blocks_x; ++x) {
        const int32_t raw = rex::x360::DesplazamientoMosaico2D(int32_t(x), int32_t(y),
                                                               pitch_blocks, log2);
        std::memcpy(data.data() + (size_t(y) * blocks_x + x) * tf.bytes, guest + raw, tf.bytes);
      }
    }
  }
  const uint32_t order = (fetch[1] >> 6) & 0x3;
  if (order && (tf.order_unit == 2 || tf.order_unit == 4)) {
    rex::x360::CambiarOrdenBytes(data.data(), data.size(), tf.order_unit, order);
  }

  if (existing != entries_.end()) {
    // v139: update in place instead of allocating a new image/staging/view every animation
    // frame. GetOrCreateView is called at most once per fetch per frame (checked_frame), so no
    // command sampled this image earlier in the current recording; the previous frame was
    // waited in Presentar. Reusing the staging buffer and image removes the ~55 MB/s NvMap churn
    // seen in v138 (which likely caused the freeze after ~25 s of two 1280x720 textures updating).
    Entry* current = existing->second.get();
    if (!current->image.image || current->staging.size < data.size() ||
        current->width != host_width || current->height != host_height ||
        current->depth != depth) {
      return current->image.view;
    }
    std::memcpy(current->staging.mapped, data.data(), data.size());
    if (!commands->Begin(error)) {
      return current->image.view;
    }
    VkCommandBuffer cmd = commands->command_buffer();
    T3dotmVkCmdTransitionImage(device_, cmd, current->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {host_width, host_height, depth};
    device_->functions().vkCmdCopyBufferToImage(cmd, current->staging.buffer, current->image.image,
                                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    T3dotmVkCmdTransitionImage(device_, cmd, current->image,
                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    current->source_hash = source_hash;
    current->checked_frame = frame_;
    if (updates_++ < 24) {
      REXLOG_INFO("[t3dotm_vk] textura actualizada {:08X} {}x{} formato {} (frame {}, in-place)", base,
                  width, height, fetch[1] & 0x3F, frame_);
    }
    return current->image.view;
  }

  auto entry = std::make_unique<Entry>();
  entry->width = host_width;
  entry->height = host_height;
  entry->depth = depth;
  entry->source_hash = source_hash;
  entry->checked_frame = frame_;
  entry->bytes = data.size();
  T3dotmVkImageDesc desc;
  desc.format = tf.format;
  desc.extent = {host_width, host_height, depth};
  if (volume) {
    desc.image_type = VK_IMAGE_TYPE_3D;
    desc.view_type = VK_IMAGE_VIEW_TYPE_3D;
  }
  desc.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!CreateT3dotmVkImage(device_, desc, entry->image, error)) {
    Fail(key, "CreateT3dotmVkImage: " + error);
    return existing == entries_.end() ? nullptr : existing->second->image.view;
  }
  if (!CreateT3dotmVkHostBuffer(device_, data.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                             entry->staging, error)) {
    DestroyT3dotmVkImage(device_, entry->image);
    Fail(key, "staging: " + error);
    return existing == entries_.end() ? nullptr : existing->second->image.view;
  }
  std::memcpy(entry->staging.mapped, data.data(), data.size());

  VkImageViewCreateInfo view_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view_info.image = entry->image.image;
  view_info.viewType = volume ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
  view_info.format = tf.format;
  view_info.components = MakeSwizzle((fetch[3] >> 1) & 0xFFF, tf.host_swizzle);
  view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  view_info.subresourceRange.levelCount = 1;
  view_info.subresourceRange.layerCount = 1;
  VkImageView swizzled_view = VK_NULL_HANDLE;
  if (device_->functions().vkCreateImageView(device_->device(), &view_info, nullptr,
                                             &swizzled_view) != VK_SUCCESS) {
    DestroyT3dotmVkHostBuffer(device_, entry->staging);
    DestroyT3dotmVkImage(device_, entry->image);
    Fail(key, "vkCreateImageView fallo");
    return existing == entries_.end() ? nullptr : existing->second->image.view;
  }
  device_->functions().vkDestroyImageView(device_->device(), entry->image.view, nullptr);
  entry->image.view = swizzled_view;

  if (!commands->Begin(error)) {
    DestroyT3dotmVkHostBuffer(device_, entry->staging);
    DestroyT3dotmVkImage(device_, entry->image);
    Fail(key, "Begin: " + error);
    return existing == entries_.end() ? nullptr : existing->second->image.view;
  }
  VkCommandBuffer cmd = commands->command_buffer();
  T3dotmVkCmdTransitionImage(device_, cmd, entry->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkBufferImageCopy region{};
  region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  region.imageSubresource.layerCount = 1;
  region.imageExtent = {host_width, host_height, depth};
  device_->functions().vkCmdCopyBufferToImage(cmd, entry->staging.buffer, entry->image.image,
                                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  T3dotmVkCmdTransitionImage(device_, cmd, entry->image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

  VkImageView result = entry->image.view;
  if (volume) {
    static uint32_t volume_logs = 0;
    if (volume_logs++ < 16) {
      REXLOG_INFO("[t3dotm_vk] v173 textura 3D {:08X} {}x{}x{} formato {} {} -> {} bytes "
                  "VK_IMAGE_TYPE_3D / VK_IMAGE_VIEW_TYPE_3D",
                  base, width, height, depth, fetch[1] & 0x3F,
                  tiled ? "mosaico" : "lineal", data.size());
    }
  }
  if (entries_.size() < 24) {
    REXLOG_INFO("[t3dotm_vk] textura {:08X} {}x{}{}{} formato {} {} pitch {} -> {} bytes VkFormat {}",
                base, width, height, volume ? "x" : "", volume ? std::to_string(depth) : "",
                fetch[1] & 0x3F, tiled ? "mosaico" : "lineal",
                uint32_t((fetch[0] >> 22) & 0x1FF) << 5, data.size(), uint32_t(tf.format));
  }
  entries_.emplace(key, std::move(entry));
  texture_bytes_ += data.size();
  return result;
}
VkSampler T3dotmVkTextureCache::GetSamplerForFetch(const uint32_t* fetch) {
  if (!device_ || !fetch) return VK_NULL_HANDLE;
  const uint32_t filter_field = (fetch[3] >> 19) & 0xFFF;  // mag 0-1, min 2-3, mip 4-5
  const uint32_t mip_field = (fetch[4] >> 2) & 0xFF;       // minimum 0-3, maximum 4-7
  const uint32_t key = ((fetch[0] >> 10) & 0x1FF) | (filter_field << 9) | (mip_field << 21) |
                       ((fetch[5] & 0x3) << 29);
  auto found = samplers_.find(key);
  if (found != samplers_.end()) return found->second;

  static constexpr VkSamplerAddressMode kWrap[8] = {
      VK_SAMPLER_ADDRESS_MODE_REPEAT,
      VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
      VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE};
  VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  info.magFilter = ((filter_field & 0x3) == 1) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
  info.minFilter = (((filter_field >> 2) & 0x3) == 1) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
  info.mipmapMode = (((filter_field >> 4) & 0x3) == 1) ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                                        : VK_SAMPLER_MIPMAP_MODE_NEAREST;
  info.addressModeU = kWrap[(fetch[0] >> 10) & 0x7];
  info.addressModeV = kWrap[(fetch[0] >> 13) & 0x7];
  info.addressModeW = kWrap[(fetch[0] >> 16) & 0x7];
  info.minLod = float(mip_field & 0xF);
  const uint32_t mip_filter = (filter_field >> 4) & 0x3;
  info.maxLod = mip_filter == 2 ? info.minLod + 0.25f
                                : std::max(info.minLod, float((mip_field >> 4) & 0xF));
  info.borderColor = (fetch[5] & 0x3) == 1 ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE
                                           : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
  info.maxAnisotropy = 1.0f;
  VkSampler sampler = VK_NULL_HANDLE;
  if (device_->functions().vkCreateSampler(device_->device(), &info, nullptr, &sampler) !=
      VK_SUCCESS) {
    if (warnings_++ < 8) REXLOG_WARN("[t3dotm_vk] textura: vkCreateSampler fallo (clave {:08X})", key);
    return VK_NULL_HANDLE;
  }
  samplers_.emplace(key, sampler);
  return sampler;
}

}  // namespace t3dotm::vk
