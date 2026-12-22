// VulkanT3dotmRenderer::Presentar, first present path: pick the swap frontbuffer's resolved texture
// (or the newest written resolved texture as a fallback) and blit it into the VulkanPresenter's
// guest output image. Gamma ramp / FXAA / lazy-frontbuffer / RB-swap presentation are not applied
// yet; this milestone is about making the new backend output any real guest image.
#include "t3dotm_vk_renderer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/logging.h>
#include <rex/math.h>
#include <rex/ui/presenter.h>
#include <rex/ui/vulkan/device.h>
#include <rex/ui/vulkan/presenter.h>

#include "t3dotm_vk_commands.h"
#include "t3dotm_vk_descriptor_pool.h"
#include "t3dotm_vk_image.h"
#include "t3dotm_vk_readback.h"
#include "t3dotm_vk_resolved_textures.h"
#include "t3dotm_vk_render_targets.h"
#include "t3dotm_vk_rt_ops.h"
#include "t3dotm_vk_texture_cache.h"

extern "C" void RexSwitchPerfCount(unsigned id);

namespace t3dotm::vk {

bool VulkanT3dotmRenderer::Presentar(rex::ui::Presenter* presenter,
                                  const rex::x360::TexturaSwap& swap, uint32_t width, uint32_t height) {
  if (!initialized_ || !presenter || !resolved_ || !commands_ || !width || !height) return false;
  if (falta_resuelta_escena_ && escena_1e1g12_frame_ == frame_index_) {
    static uint32_t scene_leftover_logs = 0;
    if (scene_leftover_logs++ < 8) {
      REXLOG_INFO("[t3dotm_vk] scene-resolve state still armed at Presentar (frame {})",
                  frame_index_);
    }
  }
  ++frame_index_;
  RexSwitchPerfCount(0);  // keeps the Switch profiler's "juego N fps" counter accurate
  std::string error;
  if (commands_->recording()) {
    // All Copiar/Dibujar calls since the previous Swap are in this one command buffer. Submit it
    // only now, then descriptors and per-draw resources from the frame can be safely recycled.
    if (!commands_->Flush(error)) {
      REXLOG_ERROR("[t3dotm_vk] Presentar: frame flush failed: {}", error);
      return false;
    }
    descriptor_pool_->Reset();
    T3dotmVkReleaseFrameDrawResources();
  }
  if (textures_) {
    // The frame command buffer has been waited; texture versions retired during it can go.
    textures_->RecycleRetired();
    textures_->AdvanceFrame();
  }
  // v143 diagnostic: the menu text renders but its background does not. Dump the centre and max
  // of every written HDR (RGBA16F) resolved image so we can tell whether the resolved render
  // targets themselves are dark, or whether the later sampling/composition is at fault.
  // This runs only every 120 Presentar calls. Each read is a full staging copy + wait, done after
  // the frame command buffer above was already submitted and waited, so it is harmless to the
  // batch/pool state (no descriptors are allocated here).
  static uint32_t hdr_diag_frames = 0;
  if ((++hdr_diag_frames % 120) == 0) {
    uint32_t diag_count = 0;
    for (const auto& entry : resolved_->textures()) {
      T3dotmVkResolvedTexture& rt = const_cast<T3dotmVkResolvedTexture&>(entry.second);
      if (!rt.written || rt.depth || rt.image.format != VK_FORMAT_R16G16B16A16_SFLOAT ||
          diag_count >= 12) {
        continue;
      }
      ++diag_count;
      const VkDeviceSize bytes = VkDeviceSize(rt.width) * rt.height * 8;
      T3dotmVkReadbackBuffer rb;
      std::string rb_error;
      if (CreateT3dotmVkReadbackBuffer(device_, bytes, rb, rb_error) &&
          commands_->Begin(rb_error)) {
        T3dotmVkCmdCopyImageToReadback(device_, commands_->command_buffer(), rt.image, bytes,
                                    rb.buffer);
        if (commands_->Flush(rb_error)) {
          const auto* raw = static_cast<const uint8_t*>(rb.mapped);
          const auto px = [&](uint32_t x, uint32_t y) {
            uint16_t h[4];
            std::memcpy(h, raw + (size_t(y) * rt.width + x) * 8, 8);
            return std::array<float, 4>{rex::xenos_half_to_float(h[0]),
                                        rex::xenos_half_to_float(h[1]),
                                        rex::xenos_half_to_float(h[2]),
                                        rex::xenos_half_to_float(h[3])};
          };
          const auto c = px(rt.width / 2, rt.height / 2);
          const auto tl = px(0, 0);
          float max_value = 0.0f;
          uint64_t nonzero = 0;
          const size_t count = size_t(rt.width) * rt.height;
          for (size_t i = 0; i < count; ++i) {
            uint16_t h[4];
            std::memcpy(h, raw + i * 8, 8);
            for (uint32_t k = 0; k < 4; ++k) {
              const float v = rex::xenos_half_to_float(h[k]);
              if (v != 0.0f) ++nonzero;
              if (std::isfinite(v)) max_value = std::max(max_value, std::abs(v));
            }
          }
          REXLOG_INFO("[t3dotm_vk] resolved diag {:08X} {}x{} fmt {} v{}: center {:.4f},{:.4f},"
                      "{:.4f},{:.4f} / top-left {:.4f},{:.4f},{:.4f},{:.4f} / max|v| {:.4f} "
                      "nonzero {}/{}",
                      entry.first, rt.width, rt.height, rt.guest_format, rt.image.version, c[0],
                      c[1], c[2], c[3], tl[0], tl[1], tl[2], tl[3], max_value, nonzero,
                      count * 4);
        } else {
          REXLOG_WARN("[t3dotm_vk] resolved diag flush failed: {}", rb_error);
        }
      } else if (!rb_error.empty()) {
        REXLOG_WARN("[t3dotm_vk] resolved diag begin failed: {}", rb_error);
      }
      DestroyT3dotmVkReadbackBuffer(device_, rb);
    }
  }
  // v145 diagnostic: the resolved temp 190A0000 is still all zero even after arming the
  // missing-1E1g3 injection state. Dump the HDR source render targets 3C2(g3) and 1E1(g12/g3)
  // so we can tell whether the scene color was ever written to those targets, or whether our
  // scaled resolve / injection state is the missing link.
  static uint32_t target_diag_frames = 0;
  // v171: v170's 15-frame cadence served its purpose (caught the row591 state) but its heavy
  // full-frame readbacks doubled frame time. Return to 120 so the game can keep progressing;
  // the new lightweight 3D5 viewport/scissor log in Dibujar needs no readback.
  if ((++target_diag_frames % 120) == 0 && targets_) {
    REXLOG_INFO("[t3dotm_vk] 3C2 draw stats: entries {} recorded {} | 1040g3 entries {} recorded {} "
                "| 1040 COLOR entries {} recorded {} | prim13 {} recorded {}",
                debug_3c2_entries_, debug_3c2_recorded_, debug_3c2_1040_entries_,
                debug_3c2_1040_recorded_, debug_3c2_1040_color_entries_,
                debug_3c2_1040_color_recorded_, debug_quad_entries_, debug_quad_recorded_);
    for (const auto& entry : targets_->colors()) {
      T3dotmVkRenderTarget& t = const_cast<T3dotmVkRenderTarget&>(entry.second);
      if (t.image.format != VK_FORMAT_R16G16B16A16_SFLOAT) continue;
      if (t.base != 0x3C2 && t.base != 0x1E1 && t.base != 0x3D5) continue;
      if (!t.image.extent.width || !t.image.extent.height) continue;
      const VkDeviceSize bytes =
          VkDeviceSize(t.image.extent.width) * t.image.extent.height * 8;
      T3dotmVkReadbackBuffer rb;
      std::string rb_error;
      if (CreateT3dotmVkReadbackBuffer(device_, bytes, rb, rb_error) &&
          commands_->Begin(rb_error)) {
        T3dotmVkCmdCopyImageToReadback(device_, commands_->command_buffer(), t.image, bytes,
                                    rb.buffer);
        if (commands_->Flush(rb_error)) {
          const auto* raw = static_cast<const uint8_t*>(rb.mapped);
          const auto px = [&](uint32_t x, uint32_t y) {
            uint16_t h[4];
            std::memcpy(h, raw + (size_t(y) * t.image.extent.width + x) * 8, 8);
            return std::array<float, 4>{rex::xenos_half_to_float(h[0]),
                                        rex::xenos_half_to_float(h[1]),
                                        rex::xenos_half_to_float(h[2]),
                                        rex::xenos_half_to_float(h[3])};
          };
          const auto c = px(t.image.extent.width / 2, t.image.extent.height / 2);
          float max_value = 0.0f;
          uint64_t nonzero = 0;
          const size_t count = size_t(t.image.extent.width) * t.image.extent.height;
          for (size_t i = 0; i < count; ++i) {
            uint16_t h[4];
            std::memcpy(h, raw + i * 8, 8);
            for (uint32_t k = 0; k < 4; ++k) {
              const float v = rex::xenos_half_to_float(h[k]);
              if (v != 0.0f) ++nonzero;
              if (std::isfinite(v)) max_value = std::max(max_value, std::abs(v));
            }
          }
          REXLOG_INFO("[t3dotm_vk] target diag {:03X}g{} {}x{} v{}: center {:.4f},{:.4f},{:.4f},"
                      "{:.4f} / max|v| {:.4f} nonzero {}/{}",
                      t.base, t.format, t.image.extent.width, t.image.extent.height,
                      t.image.version, c[0], c[1], c[2], c[3], max_value, nonzero,
                      count * 4);
        } else {
          REXLOG_WARN("[t3dotm_vk] target diag flush failed: {}", rb_error);
        }
      } else if (!rb_error.empty()) {
        REXLOG_WARN("[t3dotm_vk] target diag begin failed: {}", rb_error);
      }
      DestroyT3dotmVkReadbackBuffer(device_, rb);
    }
    // v169: v168 proved 3D5g2 1040x1040 is non-zero in the menu but all-zero in gameplay, while
    // 1E1g12/1E1g3 still contain scene data. At the gameplay transition the log creates NEW
    // packed targets 1E1g2 1040x1040 and 3D5g2 520x720; the 1040 3D5 we read may not be the
    // active one anymore. Read EVERY packed 1E1g2 / 3D5g2 target (any size).
    for (const auto& entry : targets_->colors()) {
      T3dotmVkRenderTarget& t = const_cast<T3dotmVkRenderTarget&>(entry.second);
      if ((t.base != 0x3D5 && t.base != 0x1E1) || t.format != 2 ||
          !t.image.extent.width || !t.image.extent.height) {
        continue;
      }
      const size_t count = size_t(t.image.extent.width) * t.image.extent.height;
      const VkDeviceSize bytes = VkDeviceSize(count) * 4;
      T3dotmVkReadbackBuffer rb;
      std::string rb_error;
      if (CreateT3dotmVkReadbackBuffer(device_, bytes, rb, rb_error) && commands_->Begin(rb_error)) {
        T3dotmVkCmdCopyImageToReadback(device_, commands_->command_buffer(), t.image, bytes,
                                    rb.buffer);
        if (commands_->Flush(rb_error)) {
          const auto* raw = static_cast<const uint32_t*>(rb.mapped);
          uint64_t nonzero_rgb = 0;
          uint32_t max_component = 0;
          uint32_t min_x = t.image.extent.width, max_x = 0;
          uint32_t min_y = t.image.extent.height, max_y = 0;
          for (size_t i = 0; i < count; ++i) {
            const uint32_t w = raw[i];
            const uint32_t r = w & 0x3FF, g = (w >> 10) & 0x3FF, b = (w >> 20) & 0x3FF;
            if (r | g | b) {
              ++nonzero_rgb;
              const uint32_t x = uint32_t(i % t.image.extent.width);
              const uint32_t y = uint32_t(i / t.image.extent.width);
              min_x = std::min(min_x, x);
              max_x = std::max(max_x, x);
              min_y = std::min(min_y, y);
              max_y = std::max(max_y, y);
            }
            max_component = std::max(max_component, std::max(r, std::max(g, b)));
          }
          const uint32_t cx = t.image.extent.width / 2;
          const uint32_t cy = t.image.extent.height / 2;
          REXLOG_INFO("[t3dotm_vk] v170 target diag {:03X}g2 {}x{} vkfmt {} v{}: center raw {:08X} "
                      "top-left raw {:08X} / nonzeroRGB {}/{} max10bit {} bbox x {}..{}, y {}..{}",
                      t.base, t.image.extent.width, t.image.extent.height, uint32_t(t.image.format),
                      t.image.version, raw[size_t(cy) * t.image.extent.width + cx], raw[0],
                      nonzero_rgb, count, max_component, min_x, max_x, min_y, max_y);
        } else {
          REXLOG_WARN("[t3dotm_vk] v169 packed target diag flush failed: {}", rb_error);
        }
      } else if (!rb_error.empty()) {
        REXLOG_WARN("[t3dotm_vk] v169 packed target diag begin failed: {}", rb_error);
      }
      DestroyT3dotmVkReadbackBuffer(device_, rb);
    }
    // v154: did the 3C2 draws actually pass depth/rasterization at all? Read the 1040 depth
    // targets: all-zero means no fragment wrote depth (test/write/cull/rasterization issue);
    // nonzero depth with zero 3C2 colour means the shader output or colour path is the issue.
    for (const auto& entry : targets_->depths()) {
      T3dotmVkRenderTarget& t = const_cast<T3dotmVkRenderTarget&>(entry.second);
      if (t.image.extent.width < 1000 || !t.image.extent.width || !t.image.extent.height) continue;
      const size_t count = size_t(t.image.extent.width) * t.image.extent.height;
      const VkDeviceSize bytes = VkDeviceSize(count) * 4;
      T3dotmVkReadbackBuffer rb;
      std::string rb_error;
      if (CreateT3dotmVkReadbackBuffer(device_, bytes, rb, rb_error) &&
          commands_->Begin(rb_error)) {
        T3dotmVkCmdCopyImageToReadback(device_, commands_->command_buffer(), t.image, bytes,
                                    rb.buffer);
        if (commands_->Flush(rb_error)) {
          const auto* raw = static_cast<const uint32_t*>(rb.mapped);
          uint64_t zero_depth = 0, nonzero_depth = 0, stencil_nonzero = 0;
          uint32_t min_depth = 0xFFFFFF, max_depth = 0;
          for (size_t i = 0; i < count; ++i) {
            const uint32_t word = raw[i];
            const uint32_t d = word & 0xFFFFFF;
            if (d == 0) ++zero_depth; else ++nonzero_depth;
            if (d < min_depth) min_depth = d;
            if (d > max_depth) max_depth = d;
            if (word >> 24) ++stencil_nonzero;
          }
          REXLOG_INFO("[t3dotm_vk] depth diag base {:03X}f{} {}x{}: depth0 {} depthNonzero {} "
                      "min {:06X} max {:06X} stencilNonzero {} / {}",
                      t.base, t.format, t.image.extent.width, t.image.extent.height,
                      zero_depth, nonzero_depth, min_depth, max_depth, stencil_nonzero, count);
        } else {
          REXLOG_WARN("[t3dotm_vk] depth diag flush failed: {}", rb_error);
        }
      } else if (!rb_error.empty()) {
        REXLOG_WARN("[t3dotm_vk] depth diag begin failed: {}", rb_error);
      }
      DestroyT3dotmVkReadbackBuffer(device_, rb);
    }
  }
  static bool warned_missing = false;
  static bool warned_blit = false;
  const uint32_t front_base = (swap.dword[1] & 0xFFFFF000) & 0x1FFFFFFF;
  T3dotmVkResolvedTexture* source = resolved_->Find(front_base);
  if (!source || !source->written) {
    source = nullptr;
    uint64_t best_version = 0;
    for (auto& entry : resolved_->textures()) {
      if (entry.second.written && entry.second.image.version >= best_version) {
        best_version = entry.second.image.version;
        source = const_cast<T3dotmVkResolvedTexture*>(&entry.second);
      }
    }
  }
  if (!source) {
    if (!warned_missing) {
      warned_missing = true;
      REXLOG_WARN("[t3dotm_vk] Presentar: no written resolved texture for swap base {:08X}", front_base);
    }
    return false;
  }

  static PFN_vkCmdBlitImage blit_image = nullptr;
  if (!blit_image) {
    blit_image = reinterpret_cast<PFN_vkCmdBlitImage>(
        device_->vulkan_instance()->functions().vkGetDeviceProcAddr(
            device_->device(), "vkCmdBlitImage"));
  }
  if (!blit_image) {
    if (!warned_blit) {
      warned_blit = true;
      REXLOG_ERROR("[t3dotm_vk] Presentar: vkCmdBlitImage unavailable");
    }
    return false;
  }

  // First three frames: read back a few pixels of the resolved image so the log can tell whether
  // the new backend actually produced non-black content. This is diagnostic only (full-frame
  // staging copy, before the present blit; source stays in TRANSFER_SRC_OPTIMAL).
  static uint32_t diagnostic_frames = 0;
  const uint32_t diagnostic_index = ++diagnostic_frames;
  const bool diagnostic_due = diagnostic_index <= 3 || (diagnostic_index % 120) == 0;
  if (diagnostic_due && source->image.format == VK_FORMAT_R8G8B8A8_UNORM &&
      source->width && source->height) {
    REXLOG_INFO("[t3dotm_vk] v164 Presentar source base {:08X} v{} (front_base {:08X})",
                source->base, source->image.version, front_base);
    T3dotmVkReadbackBuffer readback;
    std::string readback_error;
    const VkDeviceSize bytes = VkDeviceSize(source->width) * source->height * 4;
    if (CreateT3dotmVkReadbackBuffer(device_, bytes, readback, readback_error) &&
        commands_->Begin(readback_error)) {
      T3dotmVkCmdCopyImageToReadback(device_, commands_->command_buffer(), source->image, bytes,
                                  readback.buffer);
      if (commands_->Flush(readback_error)) {
        const auto* pixels = static_cast<const uint8_t*>(readback.mapped);
        const auto px = [&](uint32_t x, uint32_t y) {
          const uint8_t* p = pixels + (size_t(y) * source->width + x) * 4;
          return std::array<uint8_t, 4>{p[0], p[1], p[2], p[3]};
        };
        const auto c = px(source->width / 2, source->height / 2);
        const auto tl = px(0, 0);
        const auto br = px(source->width - 1, source->height - 1);
        uint64_t nonblack = 0;
        uint32_t max_rgb = 0;
        uint32_t min_x = source->width, max_x = 0;
        uint32_t min_y = source->height, max_y = 0;
        const size_t pixel_count = size_t(source->width) * source->height;
        for (size_t i = 0; i < pixel_count; ++i) {
          const uint8_t* p = pixels + i * 4;
          if (p[0] | p[1] | p[2] | p[3]) {
            ++nonblack;
            const uint32_t x = uint32_t(i % source->width);
            const uint32_t y = uint32_t(i / source->width);
            min_x = std::min(min_x, x);
            max_x = std::max(max_x, x);
            min_y = std::min(min_y, y);
            max_y = std::max(max_y, y);
          }
          max_rgb = std::max<uint32_t>(max_rgb, std::max(p[0], std::max(p[1], p[2])));
        }
        REXLOG_INFO("[t3dotm_vk] Presentar readback {}x{}: center {},{},{},{} / "
                    "top-left {},{},{},{} / bottom-right {},{},{},{} "
                    "(RGBA8), nonblack {}/{}, max RGB {}, bbox x {}..{}, y {}..{}",
                    source->width, source->height, c[0], c[1], c[2], c[3], tl[0], tl[1], tl[2], tl[3],
                    br[0], br[1], br[2], br[3], nonblack, pixel_count, max_rgb, min_x, max_x, min_y,
                    max_y);
      } else {
        REXLOG_WARN("[t3dotm_vk] Presentar readback flush failed: {}", readback_error);
      }
    } else if (!readback_error.empty()) {
      REXLOG_WARN("[t3dotm_vk] Presentar readback failed: {}", readback_error);
    }
    DestroyT3dotmVkReadbackBuffer(device_, readback);
  }
  // v164: read the final 1280x1280 RGBA8 target (2D0g0) that the color resolve copies into
  // the resolved 1F5F present source. This tells whether the final composite pass itself
  // writes black or whether the resolve/present selection is at fault.
  if (target_diag_frames % 120 == 0 && targets_) {
    for (const auto& entry : targets_->colors()) {
      T3dotmVkRenderTarget& t = const_cast<T3dotmVkRenderTarget&>(entry.second);
      if (t.base != 0x2D0 || t.image.extent.width != 1280 || t.image.extent.height != 1280 ||
          t.image.format != VK_FORMAT_R8G8B8A8_UNORM) {
        continue;
      }
      const size_t count = size_t(t.image.extent.width) * t.image.extent.height;
      const VkDeviceSize bytes = VkDeviceSize(count) * 4;
      T3dotmVkReadbackBuffer rb;
      std::string rb_error;
      if (CreateT3dotmVkReadbackBuffer(device_, bytes, rb, rb_error) && commands_->Begin(rb_error)) {
        T3dotmVkCmdCopyImageToReadback(device_, commands_->command_buffer(), t.image, bytes,
                                    rb.buffer);
        if (commands_->Flush(rb_error)) {
          const auto* raw = static_cast<const uint8_t*>(rb.mapped);
          const auto px = [&](uint32_t x, uint32_t y) {
            const uint8_t* p = raw + (size_t(y) * t.image.extent.width + x) * 4;
            return std::array<uint32_t, 4>{p[0], p[1], p[2], p[3]};
          };
          const auto c = px(640, 640);
          const auto tl = px(0, 0);
          uint64_t nonzero_pixels = 0;
          uint32_t max_channel = 0;
          uint32_t min_x = t.image.extent.width, max_x = 0;
          uint32_t min_y = t.image.extent.height, max_y = 0;
          for (size_t i = 0; i < count; ++i) {
            const uint8_t* p = raw + i * 4;
            if (p[0] | p[1] | p[2] | p[3]) {
              ++nonzero_pixels;
              const uint32_t x = uint32_t(i % t.image.extent.width);
              const uint32_t y = uint32_t(i / t.image.extent.width);
              min_x = std::min(min_x, x);
              max_x = std::max(max_x, x);
              min_y = std::min(min_y, y);
              max_y = std::max(max_y, y);
            }
            max_channel = std::max<uint32_t>(max_channel, std::max(p[0], std::max(p[1], p[2])));
          }
          REXLOG_INFO("[t3dotm_vk] v170 FINAL target 2D0g0 1280x1280 v{}: center {},{},{},{} / "
                      "top-left {},{},{},{} / nonzeroPixels {}/{} max RGB {} bbox x {}..{}, y {}..{}",
                      t.image.version, c[0], c[1], c[2], c[3], tl[0], tl[1], tl[2], tl[3],
                      nonzero_pixels, count, max_channel, min_x, max_x, min_y, max_y);
        } else {
          REXLOG_WARN("[t3dotm_vk] v164 FINAL target diag flush failed: {}", rb_error);
        }
      } else if (!rb_error.empty()) {
        REXLOG_WARN("[t3dotm_vk] v164 FINAL target diag begin failed: {}", rb_error);
      }
      DestroyT3dotmVkReadbackBuffer(device_, rb);
    }
  }

  const bool refreshed = presenter->RefreshGuestOutput(
      width, height, width, height,
      [&](rex::ui::Presenter::GuestOutputRefreshContext& base_context) -> bool {
        auto& context = static_cast<rex::ui::vulkan::VulkanPresenter::VulkanGuestOutputRefreshContext&>(
            base_context);
        context.SetIs8bpc(source->image.format == VK_FORMAT_R8G8B8A8_UNORM ||
                          source->image.format == VK_FORMAT_R8G8B8A8_UNORM);
        if (!commands_->Begin(error)) {
          REXLOG_ERROR("[t3dotm_vk] Presentar begin failed: {}", error);
          return false;
        }
        T3dotmVkImage destination;
        destination.image = context.image();
        destination.view = context.image_view();
        destination.format = rex::ui::vulkan::VulkanPresenter::kGuestOutputFormat;
        destination.extent = {width, height, 1};
        destination.mip_levels = 1;
        destination.array_layers = 1;
        destination.view_type = VK_IMAGE_VIEW_TYPE_2D;
        destination.depth = false;
        destination.layout = VK_IMAGE_LAYOUT_UNDEFINED;
        destination.alive = true;

        VkCommandBuffer cmd = commands_->command_buffer();
        T3dotmVkCmdTransitionImage(device_, cmd, source->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        T3dotmVkCmdTransitionImage(device_, cmd, destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageBlit region{};
        region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.srcSubresource.layerCount = 1;
        region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.dstSubresource.layerCount = 1;
        region.srcOffsets[0] = {0, 0, 0};
        region.srcOffsets[1] = {int32_t(source->width), int32_t(source->height), 0};
        region.dstOffsets[0] = {0, 0, 0};
        region.dstOffsets[1] = {int32_t(width), int32_t(height), 0};
        blit_image(cmd, source->image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   destination.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region,
                   VK_FILTER_NEAREST);
        T3dotmVkCmdTransitionImage(device_, cmd, destination,
                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (!commands_->Flush(error)) {
          REXLOG_ERROR("[t3dotm_vk] Presentar submit failed: {}", error);
          return false;
        }
        return true;
      });
  if (!refreshed) {
    static uint64_t failed = 0;
    if (failed++ < 8) {
      REXLOG_WARN("[t3dotm_vk] Presentar: RefreshGuestOutput failed (source {}x{} fmt {}, swap base {:08X})",
                  source->width, source->height, uint32_t(source->image.format), front_base);
    }
    return false;
  }
  {
    static uint64_t presented = 0;
    static auto last_log = std::chrono::steady_clock::now();
    if (presented == 0) {
      REXLOG_INFO("[t3dotm_vk] Presentar: first guest-output blit OK (source {}x{} fmt {}, swap base {:08X})",
                  source->width, source->height, uint32_t(source->image.format), front_base);
    }
    ++presented;
    if (presented % 120 == 0) {
      const auto now = std::chrono::steady_clock::now();
      const double ms_per_frame =
          std::chrono::duration<double, std::milli>(now - last_log).count() / 120.0;
      last_log = now;
      REXLOG_INFO("[t3dotm_vk] Presentar: {} guest-output blits so far ({:.2f} ms/frame)",
                  presented, ms_per_frame);
    }
  }
  // v188: only the screen depth root deko resets; NOT auxiliary depths and NOT 1280.
  if (auto* depth = targets_->FindDepthTarget(0, 1, 1040)) {
    if (commands_->Begin(error)) {
      const VkClearDepthStencilValue zero{};
      T3dotmVkCmdClearDepthStencilRect(device_, commands_->command_buffer(), depth->image, zero, 0, 0,
                                    depth->image.extent.width, depth->image.extent.height);
      if (!commands_->Flush(error)) REXLOG_ERROR("[t3dotm_vk] v188 depth-clear flush failed: {}", error);
    }
  }
  return refreshed;
}

}  // namespace t3dotm::vk
