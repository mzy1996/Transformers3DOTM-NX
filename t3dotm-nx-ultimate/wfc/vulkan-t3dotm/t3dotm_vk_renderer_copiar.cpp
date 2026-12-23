// VulkanT3dotmRenderer::Copiar phase 1: guest color/depth clears via target cache + command recorder.
// Resolve copies are deliberately not implemented yet; this file gets the real register decoder,
// clear-value decoder, copy rectangle and target keys executing on the new Vulkan backend.
#include "t3dotm_vk_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/graphics/xenos.h>
#include <rex/logging.h>
#include <rex/math.h>
#include <rex/memory.h>
#include <rex/ui/vulkan/device.h>
#include <rex/x360/xenos.h>
#include <rex/x360/peticion.h>

#include "t3dotm_vk_commands.h"
#include "t3dotm_vk_descriptor_pool.h"
#include "t3dotm_vk_formats.h"
#include "t3dotm_vk_image.h"
#include "t3dotm_vk_readback.h"
#include "t3dotm_vk_render_targets.h"
#include "t3dotm_vk_resolved_textures.h"
#include "t3dotm_vk_rt_ops.h"
#include "t3dotm_vk_resolve_copy.h"

namespace t3dotm::vk {
namespace {

namespace xenos = rex::graphics::xenos;

bool T3dotmReportOnce(bool& flag, const char* message) {
  if (flag) return false;
  flag = true;
  REXLOG_WARN("[t3dotm_vk] {}", message);
  return true;
}

int32_t Fixed16p8(float value) {
  if (!(std::abs(value) >= 1.0f / 512.0f)) return 0;
  const double scaled = std::clamp(double(value) * 256.0, -2147483392.0, 2147483392.0);
  return int32_t(std::lround(scaled));
}

int32_t ExtendSign15(uint32_t value) { return int32_t(value << 17) >> 17; }

// Exact copy of RenderDk/DecodificarColorBorrado: RB_COLOR_CLEAR(_LO) -> clear floats for
// the VkFormat chosen by T3dotmVkColorRenderTargetFormat.
void DecodeColorClear(uint32_t formato, uint64_t value, float out[4]) {
  using F = rex::graphics::xenos::ColorRenderTargetFormat;
  out[0] = out[1] = out[2] = 0.0f;
  out[3] = 1.0f;
  switch (F(formato)) {
    case F::k_8_8_8_8:
    case F::k_8_8_8_8_GAMMA:
      for (uint32_t j = 0; j < 4; ++j) out[j] = float((value >> (j * 8)) & 0xFF) / 255.0f;
      break;
    case F::k_2_10_10_10:
    case F::k_2_10_10_10_AS_10_10_10_10:
      for (uint32_t j = 0; j < 3; ++j) out[j] = float((value >> (j * 10)) & 0x3FF) / 0x3FF;
      out[3] = float((value >> 30) & 0x3) / 3.0f;
      break;
    case F::k_2_10_10_10_FLOAT:
    case F::k_2_10_10_10_FLOAT_AS_16_16_16_16:
      for (uint32_t j = 0; j < 3; ++j) {
        out[j] = rex::graphics::xenos::Float7e3To32(uint32_t(value >> (j * 10)) & 0x3FF);
      }
      out[3] = float((value >> 30) & 0x3) / 3.0f;
      break;
    case F::k_16_16:
    case F::k_16_16_FLOAT:
      for (uint32_t j = 0; j < 2; ++j) {
        const uint16_t component = uint16_t(value >> (j * 16));
        out[j] = formato == uint32_t(F::k_16_16_FLOAT)
                     ? rex::xenos_half_to_float(component)
                     : std::max(float(int16_t(component)) / 32767.0f, -1.0f);
      }
      break;
    case F::k_16_16_16_16:
    case F::k_16_16_16_16_FLOAT:
      for (uint32_t j = 0; j < 4; ++j) {
        const uint16_t component = uint16_t(value >> (j * 16));
        out[j] = formato == uint32_t(F::k_16_16_16_16_FLOAT)
                     ? rex::xenos_half_to_float(component)
                     : std::max(float(int16_t(component)) / 32767.0f, -1.0f);
      }
      break;
    case F::k_32_FLOAT: {
      const uint32_t component = uint32_t(value);
      std::memcpy(&out[0], &component, sizeof(component));
      break;
    }
    case F::k_32_32_FLOAT: {
      const uint32_t components[2] = {uint32_t(value), uint32_t(value >> 32)};
      std::memcpy(out, components, sizeof(components));
      break;
    }
    default:
      for (uint32_t j = 0; j < 4; ++j) out[j] = float((value >> (j * 8)) & 0xFF) / 255.0f;
      break;
  }
}

bool ResolveCopyRect(const rex::ui::vulkan::VulkanDevice* device, VkCommandBuffer cmd,
                     T3dotmVkImage& source, T3dotmVkImage& destination, int32_t sx, int32_t sy, int32_t dx,
                     int32_t dy, uint32_t width, uint32_t height) {
  T3dotmVkCmdTransitionImage(device, cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  T3dotmVkCmdTransitionImage(device, cmd, destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  if (source.format == destination.format) {
    static PFN_vkCmdCopyImage copy_image = nullptr;
    if (!copy_image) {
      copy_image = reinterpret_cast<PFN_vkCmdCopyImage>(
          device->vulkan_instance()->functions().vkGetDeviceProcAddr(
              device->device(), "vkCmdCopyImage"));
    }
    if (!copy_image) return false;
    VkImageCopy region{};
    region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.srcSubresource.layerCount = 1;
    region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.dstSubresource.layerCount = 1;
    region.srcOffset = {sx, sy, 0};
    region.dstOffset = {dx, dy, 0};
    region.extent = {width, height, 1};
    copy_image(cmd, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination.image,
               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    return true;
  }
  static PFN_vkCmdBlitImage blit_image = nullptr;
  if (!blit_image) {
    blit_image = reinterpret_cast<PFN_vkCmdBlitImage>(
        device->vulkan_instance()->functions().vkGetDeviceProcAddr(
            device->device(), "vkCmdBlitImage"));
  }
  if (!blit_image) return false;
  VkImageBlit region{};
  region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  region.srcSubresource.layerCount = 1;
  region.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  region.dstSubresource.layerCount = 1;
  region.srcOffsets[0] = {sx, sy, 0};
  region.srcOffsets[1] = {sx + int32_t(width), sy + int32_t(height), 0};
  region.dstOffsets[0] = {dx, dy, 0};
  region.dstOffsets[1] = {dx + int32_t(width), dy + int32_t(height), 0};
  blit_image(cmd, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination.image,
             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST);
  return true;
}

}  // namespace

bool VulkanT3dotmRenderer::T3dotmRectangle(const rex::x360::RegistrosCopia& reg, uint32_t pitch,
                                     int32_t& x0, int32_t& y0, int32_t& x1, int32_t& y1) {
  const uint32_t type = reg.fetch_vertices[0] & 0x3;
  const uint32_t address = reg.fetch_vertices[0] >> 2;
  const auto endian = static_cast<xenos::Endian>(reg.fetch_vertices[1] & 0x3);
  const uint32_t size = (reg.fetch_vertices[1] >> 2) & 0xFFFFFF;
  if (type != uint32_t(xenos::FetchConstantType::kVertex) || size != 3 * 2) {
    REXLOG_WARN("[t3dotm_vk] copy rectangle: unsupported vertex fetch (type {}, size {})", type, size);
    return false;
  }
  if (!memory_) return false;
  const uint8_t* vertices = memory_->TranslatePhysical(address * 4);
  if (!vertices) return false;
  const float half_pixel =
      (reg.pa_su_vtx_cntl & 0x1) == uint32_t(xenos::PixelCenter::kD3DZero) ? 0.5f : 0.0f;
  int32_t fixed[6];
  for (int i = 0; i < 6; ++i) {
    float value;
    std::memcpy(&value, vertices + i * 4, sizeof(value));
    fixed[i] = Fixed16p8(xenos::GpuSwap(value, endian) + half_pixel);
  }
  x0 = (std::min({fixed[0], fixed[2], fixed[4]}) + 127) >> 8;
  y0 = (std::min({fixed[1], fixed[3], fixed[5]}) + 127) >> 8;
  x1 = (std::max({fixed[0], fixed[2], fixed[4]}) + 127) >> 8;
  y1 = (std::max({fixed[1], fixed[3], fixed[5]}) + 127) >> 8;
  const int32_t offset_x = ExtendSign15(reg.pa_sc_window_offset & 0x7FFF);
  const int32_t offset_y = ExtendSign15((reg.pa_sc_window_offset >> 16) & 0x7FFF);
  if ((reg.pa_su_sc_mode_cntl >> 16) & 0x1) {
    x0 += offset_x;
    y0 += offset_y;
    x1 += offset_x;
    y1 += offset_y;
  }
  int32_t left = int32_t(reg.pa_sc_window_scissor_tl & 0x3FFF);
  int32_t top = int32_t((reg.pa_sc_window_scissor_tl >> 16) & 0x3FFF);
  int32_t right = int32_t(reg.pa_sc_window_scissor_br & 0x3FFF);
  int32_t bottom = int32_t((reg.pa_sc_window_scissor_br >> 16) & 0x3FFF);
  if (!((reg.pa_sc_window_scissor_tl >> 31) & 0x1)) {
    left += offset_x;
    top += offset_y;
    right += offset_x;
    bottom += offset_y;
  }
  left = std::max(left, 0);
  top = std::max(top, 0);
  right = std::max(right, left);
  bottom = std::max(bottom, top);
  x0 = std::clamp(x0, left, right);
  y0 = std::clamp(y0, top, bottom);
  x1 = std::clamp(x1, left, right);
  y1 = std::clamp(y1, top, bottom);
  x0 &= ~int32_t(7);
  y0 &= ~int32_t(7);
  x1 = (x1 + 7) & ~int32_t(7);
  y1 = (y1 + 7) & ~int32_t(7);
  const int32_t aligned_pitch = int32_t(pitch & ~uint32_t(7));
  x0 = std::min(x0, aligned_pitch);
  x1 = std::min(x1, aligned_pitch);
  if (x0 >= x1 || y0 >= y1) return false;
  return true;
}

bool VulkanT3dotmRenderer::Copiar(const rex::x360::RegistrosCopia& reg) {
  if (!initialized_ || !targets_ || !commands_) return false;
  const uint32_t control = reg.rb_copy_control;
  const uint32_t source = control & 0x7;
  const bool clear_color = (control >> 8) & 0x1;
  const uint32_t command = (control >> 20) & 0x3;
  const bool copy = command == uint32_t(xenos::CopyCommand::kRaw) ||
                    command == uint32_t(xenos::CopyCommand::kConvert);
  const uint32_t pitch = reg.rb_surface_info & 0x3FFF;
  static bool warned_depth_resolve = false;
  static bool warned_target = false;
  static bool warned_command = false;
  static unsigned clears = 0;
  if (!pitch) return false;

  int32_t x0, y0, x1, y1;
  if (!T3dotmRectangle(reg, pitch, x0, y0, x1, y1)) return false;
  if (source >= rex::graphics::xenos::kMaxColorRenderTargets) {
    if (copy) T3dotmReportOnce(warned_depth_resolve, "depth resolve copy not implemented; clear only");
    if (!((control >> 9) & 0x1)) return true;
    const uint32_t info = reg.rb_depth_info;
    auto* depth = targets_->GetDepthTarget(info & 0xFFF, (info >> 16) & 0x1, pitch);
    if (!depth) {
      T3dotmReportOnce(warned_target, "depth target creation failed (format/pitch)");
      return false;
    }
    std::string error;
    if (!commands_->Begin(error)) {
      REXLOG_ERROR("[t3dotm_vk] clear begin failed: {}", error);
      return false;
    }
    VkClearDepthStencilValue clear{};
    clear.depth = float(reg.rb_depth_clear >> 8) / 16777215.0f;
    clear.stencil = uint8_t(reg.rb_depth_clear & 0xFF);
    T3dotmVkCmdClearDepthStencilRect(device_, commands_->command_buffer(), depth->image, clear, x0, y0,
                                  uint32_t(x1 - x0), uint32_t(y1 - y0));
    if (!commands_->SubmitAndWait(error)) {
      REXLOG_ERROR("[t3dotm_vk] depth clear submit failed: {}", error);
      return false;
    }
    if (clears++ < 16) {
      REXLOG_INFO("[t3dotm_vk] depth clear base {:03X} fmt {} pitch {} rect {}x{} {} {}", info & 0xFFF,
                  (info >> 16) & 1, pitch, x1 - x0, y1 - y0, x0, y0);
    }
    return true;
  }

  const uint32_t color_info = reg.rb_color_info[source];
  const uint32_t color_format = (color_info >> 16) & 0xF;
  if (T3dotmVkColorRenderTargetFormat(color_format) == VK_FORMAT_UNDEFINED) {
    T3dotmReportOnce(warned_target, "unsupported color render-target format (clear)");
    return false;
  }
  auto* target = targets_->GetColorTarget(color_info & 0xFFF, color_format, pitch);
  if (!target) {
    T3dotmReportOnce(warned_target, "color target creation failed (format/pitch)");
    return false;
  }

  std::string error;
  bool begun = false;
  if (copy) {
    static bool warned_bias = false;
    static bool warned_resolve_format = false;
    static bool warned_resolved_target = false;
    static unsigned resolves = 0;
    const uint32_t destination_info = reg.rb_copy_dest_info;
    const uint32_t destination_format = (destination_info >> 7) & 0x3F;
    const int32_t exp_bias = int32_t(destination_info << 10) >> 26;
    if ((destination_info >> 3) & 0x1) {
      T3dotmReportOnce(warned_resolved_target, "resolve to 3D/array resolved texture not implemented");
    } else if (T3dotmVkColorResolvedFormat(destination_format) == VK_FORMAT_UNDEFINED) {
      T3dotmReportOnce(warned_resolve_format, "unsupported color resolve destination format");
    } else if (!resolved_) {
      T3dotmReportOnce(warned_resolved_target, "resolved texture cache is not initialized");
    } else {
      const uint32_t destination_pitch = reg.rb_copy_dest_pitch & 0x3FFF;
      const uint32_t destination_height = (reg.rb_copy_dest_pitch >> 16) & 0x3FFF;
      if (!destination_pitch || !destination_height) {
        T3dotmReportOnce(warned_resolved_target, "resolve destination has zero pitch/height");
      } else {
        const uint32_t base_x = uint32_t(x0) & ~uint32_t(31);
        const uint32_t base_y = uint32_t(y0) & ~uint32_t(31);
        const uint32_t base = reg.rb_copy_dest_base +
                              uint32_t(rex::x360::DesplazamientoMosaico2D(
                                  int32_t(base_x), int32_t(base_y), destination_pitch, 2));
        const uint32_t base_resolved = base & 0x1FFFFFFF;
        const uint32_t dx = uint32_t(x0) - base_x;
        const uint32_t dy = uint32_t(y0) - base_y;
        const uint32_t resolve_width = uint32_t(x1 - x0);
        const uint32_t texture_width =
            x0 == 0 && resolve_width < destination_pitch && resolve_width + 32 > destination_pitch
                ? resolve_width
                : destination_pitch;
        auto* resolved = resolved_->GetOrCreate(base_resolved, texture_width, destination_height,
                                                 destination_format, (destination_info >> 24) & 0x1,
                                                 false);
        if (!resolved) {
          T3dotmReportOnce(warned_resolved_target, "resolved texture creation failed (format/size)");
        } else {
          const uint32_t request_width =
              std::min(uint32_t(x1 - x0), target->pitch - uint32_t(x0));
          const uint32_t request_height =
              std::min(uint32_t(y1 - y0), target->height - uint32_t(y0));
          const uint32_t fits_width = resolved->width > dx ? resolved->width - dx : 0;
          const uint32_t fits_height = resolved->height > dy ? resolved->height - dy : 0;
          const uint32_t width = std::min(request_width, fits_width);
          const uint32_t height = std::min(request_height, fits_height);
          if (width && height) {
            bool copied = false;
            // v140: exp_bias resolves are recorded into the same batched command buffer as the
            // normal draws. v139 proved they are not rare (two per frame at the menu), so the
            // old flush/wait + descriptor-pool reset around every scaled copy destroyed batching
            // and was likely also the stress behind the MMU fault. Push constants carry the
            // per-copy parameters; one descriptor set comes from the normal 1024-set pool.
            if (exp_bias != 0 && resolve_copy_ && resolve_copy_->ready()) {
              const float escala = std::exp2(float(exp_bias));
              VkDescriptorSet copy_set =
                  descriptor_pool_->Allocate(resolve_copy_->descriptor_set_layout());
              if (!copy_set) {
                // Pool exhausted mid-batch: flush what is recorded (this waits), recycle it,
                // then retry the allocation.
                if (commands_->recording()) {
                  if (!commands_->Flush(error)) {
                    REXLOG_ERROR("[t3dotm_vk] resolve exp_bias flush failed: {}", error);
                    return false;
                  }
                  descriptor_pool_->Reset();
                  T3dotmVkReleaseFrameDrawResources();
                  begun = false;
                }
                copy_set = descriptor_pool_->Allocate(resolve_copy_->descriptor_set_layout());
              }
              if (copy_set) {
                static uint32_t copy_begin_logs = 0;
                if (copy_begin_logs++ < 64) {
                  REXLOG_INFO("[t3dotm_vk] exp_bias scaled copy record {:03X} {}x{}+{},{} -> {:03X} "
                              "scale {} (batched)",
                              color_info & 0xFFF, width, height, x0, y0, base_resolved, escala);
                }
                copied = resolve_copy_->Record(target->image, uint32_t(x0), uint32_t(y0), width,
                                               height, resolved->image, dx, dy, escala,
                                               commands_.get(), copy_set, error);
                if (copied) {
                  begun = true;
                  static uint32_t exp_resolves = 0;
                  if (exp_resolves++ < 16) {
                    REXLOG_INFO("[t3dotm_vk] color resolve (exp_bias {} scale {}) base {:03X} fmt {} "
                                "{}x{} -> {}x{} {}x{}+{},{}",
                                exp_bias, escala, base_resolved, destination_format, target->pitch,
                                target->height, resolved->width, resolved->height, width, height, dx,
                                dy);
                  }
                } else {
                  REXLOG_WARN("[t3dotm_vk] resolve exp_bias scaled copy record failed: {}", error);
                }
              } else {
                REXLOG_WARN("[t3dotm_vk] resolve exp_bias descriptor set allocation failed");
              }
            } else {
              if (!begun) {
                if (!commands_->Begin(error)) {
                  REXLOG_ERROR("[t3dotm_vk] resolve begin failed: {}", error);
                  return false;
                }
                begun = true;
              }
              copied = ResolveCopyRect(device_, commands_->command_buffer(), target->image,
                                       resolved->image, x0, y0, int32_t(dx), int32_t(dy), width,
                                       height);
              if (exp_bias != 0) {
                T3dotmReportOnce(warned_bias,
                              "resolve exp_bias scale unavailable; copied without 2^bias");
              }
            }
            if (copied) {
              resolved->written = true;
              ++resolved->image.version;
              // deko RenderDk v95 (destinos.cpp:1135): remember the 1E1g12 resolve target and
              // whether the following 1E1g3 scene resolve into that same temp happened.
              // Dibujar injects the missing scene resolve before a 3D5f2 draw in this frame.
              if ((color_info & 0xFFF) == 0x1E1) {
                if (color_format == 12) {
                  escena_1e1g12_base_ = base_resolved;
                  escena_1e1g12_frame_ = frame_index_;
                  falta_resuelta_escena_ = true;
                  static uint32_t scene_armed_logs = 0;
                  if (scene_armed_logs++ < 8) {
                    REXLOG_INFO("[t3dotm_vk] scene-resolve state armed from 1E1g12 -> {:08X} "
                                "(frame {})",
                                base_resolved, frame_index_);
                  }
                } else if (color_format == 3 && base_resolved == escena_1e1g12_base_) {
                  if (falta_resuelta_escena_) {
                    static uint32_t scene_disarmed_logs = 0;
                    if (scene_disarmed_logs++ < 16) {
                      REXLOG_INFO("[t3dotm_vk] scene-resolve state disarmed by 1E1g3 -> {:08X} "
                                  "(frame {})",
                                  base_resolved, frame_index_);
                    }
                  }
                  falta_resuelta_escena_ = false;
                }
              }
              if (resolves++ < 16) {
                REXLOG_INFO("[t3dotm_vk] color resolve base {:03X} fmt {} {}x{} -> {}x{} {}x{}+{},{}",
                            base_resolved, destination_format, target->pitch, target->height,
                            resolved->width, resolved->height, width, height, dx, dy);
              }
            } else {
              T3dotmReportOnce(warned_resolve_format, "vkCmdCopyImage/vkCmdBlitImage unavailable");
            }
          }
        }
      }
    }
  }

  // v150 diagnostic: the v149 log proves a COLOR pass writes 3C2 and a scaled resolve copies it
  // to 190A0000, then 3C2 is cleared before Presentar. Thus the old Presentar-time target diag
  // (always zero) was the POST-CLEAR state and could not tell whether the source was non-zero
  // at resolve time. Read 3C2 right here, after the pending resolve was submitted and waited,
  // but BEFORE the following clear. First occurrence + every 120 frames only.
  if (clear_color && (color_info & 0xFFF) == 0x3C2 && color_format == 3 && pitch == 1040 &&
      debug_3c2_1040_color_recorded_ > 0) {
    static uint64_t preclear_last_frame = UINT64_MAX;
    static uint32_t preclear_logs = 0;
    // Use a relative interval: the previous modulo-based gate only fired at frames839/840
    // and then somehow not again for the rest of the run. A delta is robust to any stepping.
    if (preclear_last_frame == UINT64_MAX ||
        frame_index_ >= preclear_last_frame + 120) {
      preclear_last_frame = frame_index_;
      if (commands_->recording() && !commands_->Flush(error)) {
        REXLOG_ERROR("[t3dotm_vk] 3C2 preclear diag flush failed: {}", error);
        return false;
      }
      descriptor_pool_->Reset();
      T3dotmVkReleaseFrameDrawResources();
      const VkDeviceSize preclear_bytes =
          VkDeviceSize(target->image.extent.width) * target->image.extent.height * 8;
      T3dotmVkReadbackBuffer preclear_rb;
      std::string preclear_error;
      if (CreateT3dotmVkReadbackBuffer(device_, preclear_bytes, preclear_rb, preclear_error) &&
          commands_->Begin(preclear_error)) {
        T3dotmVkCmdCopyImageToReadback(device_, commands_->command_buffer(), target->image,
                                    preclear_bytes, preclear_rb.buffer);
        if (commands_->Flush(preclear_error)) {
          const auto* raw = static_cast<const uint8_t*>(preclear_rb.mapped);
          const auto read_px = [&](uint32_t x, uint32_t y, float out[4]) {
            uint16_t h[4];
            std::memcpy(h, raw + (size_t(y) * target->image.extent.width + x) * 8, 8);
            for (uint32_t k = 0; k < 4; ++k) out[k] = rex::xenos_half_to_float(h[k]);
          };
          float pc[4], ptl[4];
          read_px(target->image.extent.width / 2, target->image.extent.height / 2, pc);
          read_px(0, 0, ptl);
          float pmax = 0.0f;
          uint64_t pnonzero = 0;
          const size_t pcount = size_t(target->image.extent.width) * target->image.extent.height;
          for (size_t i = 0; i < pcount; ++i) {
            uint16_t h[4];
            std::memcpy(h, raw + i * 8, 8);
            for (uint32_t k = 0; k < 4; ++k) {
              const float v = rex::xenos_half_to_float(h[k]);
              if (v != 0.0f) ++pnonzero;
              if (std::isfinite(v)) pmax = std::max(pmax, std::abs(v));
            }
          }
          ++preclear_logs;
          REXLOG_INFO("[t3dotm_vk] 3C2 preclear diag frame {}: center {:.4f},{:.4f},{:.4f},{:.4f} / "
                      "top-left {:.4f},{:.4f},{:.4f},{:.4f} / max|v| {:.4f} nonzero {}/{} "
                      "(1040g3 COLOR recorded {}, sample {})",
                      frame_index_, pc[0], pc[1], pc[2], pc[3], ptl[0], ptl[1], ptl[2], ptl[3],
                      pmax, pnonzero, pcount * 4, debug_3c2_1040_color_recorded_, preclear_logs);
        } else {
          REXLOG_WARN("[t3dotm_vk] 3C2 preclear diag readback flush failed: {}", preclear_error);
        }
      } else if (!preclear_error.empty()) {
        REXLOG_WARN("[t3dotm_vk] 3C2 preclear diag begin failed: {}", preclear_error);
      }
      DestroyT3dotmVkReadbackBuffer(device_, preclear_rb);
      // Flush above ended recording; the regular clear path must Begin a fresh command buffer.
      begun = false;
    }
  }

  if (clear_color) {
    const uint64_t value = uint64_t(reg.rb_color_clear) | (uint64_t(reg.rb_color_clear_lo) << 32);
    float floats[4];
    DecodeColorClear(color_format, value, floats);
    VkClearColorValue clear{};
    std::memcpy(clear.float32, floats, sizeof(floats));
    if (!begun) {
      if (!commands_->Begin(error)) {
        REXLOG_ERROR("[t3dotm_vk] color clear begin failed: {}", error);
        return false;
      }
      begun = true;
    }
    T3dotmVkCmdClearColorRect(device_, commands_->command_buffer(), target->image, clear, x0, y0,
                           uint32_t(x1 - x0), uint32_t(y1 - y0));
    REXLOG_INFO("[t3dotm_vk] color clear base {:03X} fmt {} pitch {} rect {}x{} {} {}", color_info & 0xFFF,
                color_format, pitch, x1 - x0, y1 - y0, x0, y0);
  }
  if ((control >> 9) & 0x1) {
    const uint32_t info = reg.rb_depth_info;
    auto* depth = targets_->GetDepthTarget(info & 0xFFF, (info >> 16) & 0x1, pitch);
    if (depth) {
      if (!begun) {
        if (!commands_->Begin(error)) {
          REXLOG_ERROR("[t3dotm_vk] depth clear begin failed: {}", error);
          return false;
        }
        begun = true;
      }
      VkClearDepthStencilValue clear{};
      clear.depth = float(reg.rb_depth_clear >> 8) / 16777215.0f;
      clear.stencil = uint8_t(reg.rb_depth_clear & 0xFF);
      T3dotmVkCmdClearDepthStencilRect(device_, commands_->command_buffer(), depth->image, clear, x0, y0,
                                    uint32_t(x1 - x0), uint32_t(y1 - y0));
    } else {
      T3dotmReportOnce(warned_target, "depth target creation failed (format/pitch)");
    }
  }
  if (!begun) {
    if (!warned_command) {
      warned_command = true;
      REXLOG_WARN("[t3dotm_vk] copy command without a clear has no implementation yet");
    }
    return true;
  }
  if (!commands_->SubmitAndWait(error)) {
    REXLOG_ERROR("[t3dotm_vk] clear submit failed: {}", error);
    return false;
  }
  return true;
}

}  // namespace t3dotm::vk
