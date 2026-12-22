// VulkanT3dotmRenderer::Dibujar, first real draw attempt. This is deliberately a single live draw
// bring-up path: real T3DOTM shaders, real guest vertices/indices, real constants, our descriptor
// layout and a dynamic-rendering pass. Textures are a valid 1x1 dummy for now (the T3DOTM texture
// cache is not ported yet); blend/cull/stencil and the sky/dedup optimizations are also pending.
#include "t3dotm_vk_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <rex/graphics/registers.h>
#include <rex/graphics/xenos.h>
#include <rex/logging.h>
#include <rex/math.h>
#include <rex/memory.h>
#include <rex/ui/vulkan/device.h>
#include <rex/x360/peticion.h>
#include <rex/x360/shader_entry.h>
#include <rex/x360/xenos.h>

#include "t3dotm_vk_buffer.h"
#include "t3dotm_vk_commands.h"
#include "t3dotm_vk_descriptor_layout.h"
#include "t3dotm_vk_descriptor_pool.h"
#include "t3dotm_vk_formats.h"
#include "t3dotm_vk_image.h"
#include "t3dotm_vk_pipeline.h"
#include "t3dotm_vk_render_targets.h"
#include "t3dotm_vk_resolved_textures.h"
#include "t3dotm_vk_resolve_copy.h"
#include "t3dotm_vk_rectangle.h"
#include "t3dotm_vk_rt_ops.h"
#include "t3dotm_vk_texture_cache.h"
#include "t3dotm_vk_vertex_input.h"

namespace t3dotm::vk {
namespace {

namespace gr = rex::graphics;
namespace gx = rex::graphics::xenos;

constexpr uint32_t kUboBytesVs = 4096;
constexpr uint32_t kUboBytesPs = 4096;
constexpr uint32_t kUboBytesShared = 512;
constexpr uint32_t kUboBytesAllSlots = kUboBytesVs + kUboBytesPs + kUboBytesShared;

struct FirstDrawResources {
  const rex::ui::vulkan::VulkanDevice* device = nullptr;
  T3dotmVkImage dummy;
  VkSampler sampler = VK_NULL_HANDLE;
  std::array<T3dotmVkHostBuffer, 16> vertices{};
  T3dotmVkHostBuffer indices{};
  T3dotmVkHostBuffer uniform_slots{};
  T3dotmVkHostBuffer globals{};

  ~FirstDrawResources() {
    if (!device) return;
    // v181: Flush already waited for the GPU fence before this runs; keep the allocations for
    // the next draw instead of destroying/recreating and remapping them every time.
    for (auto& b : vertices) ReleaseT3dotmVkHostBuffer(device, b);
    ReleaseT3dotmVkHostBuffer(device, indices);
    ReleaseT3dotmVkHostBuffer(device, uniform_slots);
    ReleaseT3dotmVkHostBuffer(device, globals);
    if (sampler) device->functions().vkDestroySampler(device->device(), sampler, nullptr);
    DestroyT3dotmVkImage(device, dummy);
  }
};

// Draws are recorded into one command buffer for the whole frame (T3dotmVkCommandRecorder::batch_mode).
// Their buffers/images/descriptors therefore stay alive until the frame is flushed in Presentar().
std::vector<FirstDrawResources*> g_frame_draw_resources;
uint32_t g_pending_draws = 0;

// v132: the 12 dummy texture/sampler bindings and the constant 16-byte globals UBO do not
// change between draws. They were being re-created, cleared and transitioned (with an
// ALL_COMMANDS barrier!) for every draw, which is deadly once the viewport fix made the game
// actually shade full-screen geometry. Keep one persistent dummy image in SHADER_READ_ONLY,
// one sampler and one globals UBO for the renderer's lifetime.
struct PersistentDrawState {
  const rex::ui::vulkan::VulkanDevice* device = nullptr;
  T3dotmVkImage dummy;
  // Transformers-nx (Renut) video.cpp:301-335 keeps a separate null Texture3D beside the
  // null Texture2D and selects it by sampler dimension. A failed/mismatched volume fetch must
  // not fall back to the 2D dummy when the shader declared Texture3D.
  T3dotmVkImage dummy3d;
  VkSampler sampler = VK_NULL_HANDLE;
  T3dotmVkHostBuffer globals;
  bool ready = false;
};
PersistentDrawState g_persistent_draw;

bool EnsurePersistentDraw(const rex::ui::vulkan::VulkanDevice* device, std::string& error) {
  if (g_persistent_draw.ready && g_persistent_draw.device == device) return true;
  if (g_persistent_draw.device && g_persistent_draw.device != device) {
    error = "persistent draw state belongs to another VulkanDevice";
    return false;
  }
  T3dotmVkImageDesc dummy_desc;
  dummy_desc.format = VK_FORMAT_R8G8B8A8_UNORM;
  dummy_desc.extent = {1, 1, 1};
  dummy_desc.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (!CreateT3dotmVkImage(device, dummy_desc, g_persistent_draw.dummy, error)) return false;
  T3dotmVkImageDesc dummy3d_desc = dummy_desc;
  dummy3d_desc.image_type = VK_IMAGE_TYPE_3D;
  dummy3d_desc.view_type = VK_IMAGE_VIEW_TYPE_3D;
  if (!CreateT3dotmVkImage(device, dummy3d_desc, g_persistent_draw.dummy3d, error)) {
    DestroyT3dotmVkImage(device, g_persistent_draw.dummy);
    return false;
  }
  VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler_info.magFilter = VK_FILTER_NEAREST;
  sampler_info.minFilter = VK_FILTER_NEAREST;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  sampler_info.maxLod = VK_LOD_CLAMP_NONE;
  if (device->functions().vkCreateSampler(device->device(), &sampler_info, nullptr,
                                          &g_persistent_draw.sampler) != VK_SUCCESS) {
    error = "vkCreateSampler (persistent dummy) failed";
    DestroyT3dotmVkImage(device, g_persistent_draw.dummy);
    DestroyT3dotmVkImage(device, g_persistent_draw.dummy3d);
    return false;
  }
  if (!CreateT3dotmVkHostBuffer(device, 16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                             g_persistent_draw.globals, error)) {
    device->functions().vkDestroySampler(device->device(), g_persistent_draw.sampler, nullptr);
    g_persistent_draw.sampler = VK_NULL_HANDLE;
    DestroyT3dotmVkImage(device, g_persistent_draw.dummy);
    DestroyT3dotmVkImage(device, g_persistent_draw.dummy3d);
    return false;
  }
  const uint32_t manual = 2;
  std::memcpy(g_persistent_draw.globals.mapped, &manual, sizeof(manual));
  g_persistent_draw.device = device;
  g_persistent_draw.ready = true;
  return true;
}

bool ComputeViewport(const uint32_t* r, uint32_t target_width, uint32_t target_height,
                     float viewport[6], float ndc[4], VkRect2D& scissor) {
  // Discard/amplify (viewport scale/offset) enables live in PA_CL_VTE_CNTL, NOT in
  // PA_SU_VTX_CNTL. This was reading the wrong register, so the first RectangleList draw
  // got a near-degenerate default viewport and resolved all-black.
  const uint32_t vte = r[gr::XE_GPU_REG_PA_CL_VTE_CNTL];
  const float scale_x = (vte & 0x1) ? rex::x360::Flotante(r[gr::XE_GPU_REG_PA_CL_VPORT_XSCALE]) : 1.0f;
  const float center_x = (vte & 0x2) ? rex::x360::Flotante(r[gr::XE_GPU_REG_PA_CL_VPORT_XOFFSET]) : 0.0f;
  const float scale_y = (vte & 0x4) ? rex::x360::Flotante(r[gr::XE_GPU_REG_PA_CL_VPORT_YSCALE]) : 1.0f;
  const float center_y = (vte & 0x8) ? rex::x360::Flotante(r[gr::XE_GPU_REG_PA_CL_VPORT_YOFFSET]) : 0.0f;
  const float scale_z = (vte & 0x10) ? rex::x360::Flotante(r[gr::XE_GPU_REG_PA_CL_VPORT_ZSCALE]) : 1.0f;
  const float center_z = (vte & 0x20) ? rex::x360::Flotante(r[gr::XE_GPU_REG_PA_CL_VPORT_ZOFFSET]) : 0.0f;
  const uint32_t window = r[gr::XE_GPU_REG_PA_SC_WINDOW_OFFSET];
  const int32_t window_x = int32_t((window & 0x7FFF) << 17) >> 17;
  const int32_t window_y = int32_t(((window >> 16) & 0x7FFF) << 17) >> 17;
  const uint32_t sc_mode = r[gr::XE_GPU_REG_PA_SU_SC_MODE_CNTL];
  const float cx = center_x + (((sc_mode >> 16) & 0x1) ? float(window_x) : 0.0f);
  const float cy = center_y + (((sc_mode >> 16) & 0x1) ? float(window_y) : 0.0f);
  viewport[0] = cx - std::abs(scale_x);
  // v139: deko3d's clip-space Y points up like Direct3D; Vulkan's points down. Keep the
  // Vulkan viewport top-left/positive and move the guest sign into the T3DOTM ndc_scale
  // constants, exactly like the old Vulkan path's GetHostViewportInfo(origin_bottom_left=false):
  //   ndc_scale.x = signed scale_x / |scale_x|, ndc_scale.y = signed scale_y / |scale_y|.
  // The previous port used deko's viewport + identity XY ndc, which rendered everything
  // vertically mirrored; negative x/y scales (flipped targets) were mirrored horizontally too.
  viewport[1] = cy - std::abs(scale_y);
  viewport[2] = 2.0f * std::abs(scale_x);
  viewport[3] = 2.0f * std::abs(scale_y);
  viewport[4] = std::clamp(center_z, 0.0f, 1.0f);
  viewport[5] = std::clamp(center_z + scale_z, 0.0f, 1.0f);
  ndc[0] = scale_x < 0.0f ? -1.0f : 1.0f;
  ndc[1] = scale_y < 0.0f ? -1.0f : 1.0f;
  ndc[2] = 0.0f;
  ndc[3] = 0.0f;
  const bool no_clip = (r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL] >> 16) & 0x1;
  if (no_clip) {
    const float w = float(target_width), h = float(target_height);
    ndc[0] = scale_x * 2.0f / w;
    ndc[2] = (cx - w * 0.5f) * 2.0f / w;
    // Vulkan NDC Y points down, unlike deko3d's Direct3D-like clip Y. Keep the signed
    // scale_y here (the old deko formula had both signs negated to compensate its Y-up NDC).
    ndc[1] = scale_y * 2.0f / h;
    ndc[3] = (cy - h * 0.5f) * 2.0f / h;
    viewport[0] = 0.0f;
    viewport[1] = 0.0f;
    viewport[2] = w;
    viewport[3] = h;
  }
  if (viewport[2] < 1.0f || std::abs(viewport[3]) < 1.0f) return false;
  const uint32_t tl = r[gr::XE_GPU_REG_PA_SC_WINDOW_SCISSOR_TL];
  const uint32_t br = r[gr::XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR];
  int32_t x0 = int32_t(tl & 0x3FFF), y0 = int32_t((tl >> 16) & 0x3FFF);
  int32_t x1 = int32_t(br & 0x3FFF), y1 = int32_t((br >> 16) & 0x3FFF);
  if (!((tl >> 31) & 0x1)) {
    x0 += window_x;
    y0 += window_y;
    x1 += window_x;
    y1 += window_y;
  }
  x0 = std::clamp(x0, 0, int32_t(target_width));
  x1 = std::clamp(x1, 0, int32_t(target_width));
  y0 = std::clamp(y0, 0, int32_t(target_height));
  y1 = std::clamp(y1, 0, int32_t(target_height));
  if (x1 <= x0 || y1 <= y0) return false;
  scissor = {{x0, y0}, {uint32_t(x1 - x0), uint32_t(y1 - y0)}};
  return true;
}

void FillSharedConstants(const rex::x360::PeticionDibujo& p, const T3dotmVkVertexInput& input,
                         uint32_t vmin, const float viewport[6], const float ndc[4],
                         const T3dotmVkResolvedCache* resolved, uint32_t shared[128],
                         uint32_t& specialization_out) {
  std::memset(shared, 0, sizeof(uint32_t) * 128);
  specialization_out = input.specialization;
  const uint32_t* r = p.registros;
  uint32_t gamma_masks[2] = {0, 0};
  if (p.ps) {
    for (const rex::x360::SamplerShader& sampler : p.ps->samplers) {
      if (sampler.registro >= 16) continue;
      const uint32_t* fetch = r + rex::x360::kRegFetch + uint32_t(sampler.registro) * 6;
      uint32_t bits = 0;
      for (uint32_t c = 0; c < 4; ++c) {
        if (((fetch[0] >> (2 + c * 2)) & 3u) == 3u) bits |= uint32_t(1) << c;
      }
      gamma_masks[sampler.registro / 8] |= bits << (4 * (sampler.registro % 8));
    }
  }
  if (gamma_masks[0] || gamma_masks[1]) specialization_out |= uint32_t(1) << 10;
  // Same defaults as the deko3d T3DOTM mainline: shaders use shared per-sampler 1/size words
  // (g_UboCompartidas words 90..121) and the cheaper one-tap PCF shadow fetch.
  specialization_out |= (uint32_t(1) << 9) | (uint32_t(1) << 15);
  if (p.ps) {
    for (const rex::x360::SamplerShader& sampler : p.ps->samplers) {
      if (sampler.registro >= 16) continue;
      const uint32_t* fetch = r + rex::x360::kRegFetch + uint32_t(sampler.registro) * 6;
      const uint32_t dimension = (fetch[5] >> 9) & 0x3;
      const bool volume = dimension == uint32_t(gx::DataDimension::k3D);
      uint32_t width = volume ? (fetch[2] & 0x7FF) + 1 : (fetch[2] & 0x1FFF) + 1;
      uint32_t height = volume ? ((fetch[2] >> 11) & 0x7FF) + 1
                               : ((fetch[2] >> 13) & 0x1FFF) + 1;
      // v142: deko RenderDk::PrepararTextura overwrites ancho_out/alto_out with the resolved
      // image's real dimensions before writing the per-sampler inverse-size shared words.
      // The fetch constant can describe a different (pre-resolve) size; using it for a
      // resolved sampler makes post-process/background fetches sample at the wrong scale.
      if (resolved) {
        const uint32_t fetch_base = ((fetch[1] >> 12) << 12) & 0x1FFFFFFF;
        if (const T3dotmVkResolvedTexture* rt = resolved->Find(fetch_base)) {
          if (rt->written) {
            width = rt->width;
            height = rt->height;
          }
        }
      }
      const float inv[2] = {width ? 1.0f / float(width) : 0.0f,
                            height ? 1.0f / float(height) : 0.0f};
      std::memcpy(&shared[90 + sampler.registro * 2], inv, sizeof(inv));
    }
  }
  shared[64] = (r[rex::x360::kRegBooleanos] & 0xFFFF) |
               ((r[rex::x360::kRegBooleanos + 4] & 0xFFFF) << 16);
  shared[65] = 0;
  shared[126] = r[gr::XE_GPU_REG_SHADER_CONSTANT_LOOP_00 + 31] & 0xFF;
  if (p.ps) {
    const uint32_t color_control = r[gr::XE_GPU_REG_RB_COLORCONTROL];
    if (((color_control >> 3) & 1) && (color_control & 7) != 7) {
      const float threshold = rex::x360::Flotante(r[gr::XE_GPU_REG_RB_ALPHA_REF]);
      std::memcpy(&shared[68], &threshold, sizeof(threshold));
      const uint32_t function = color_control & 7;
      shared[69] = function;
      specialization_out |= 0x2u | (function << 16);
    }
  }
  static constexpr uint32_t kInfoColor[4] = {gr::XE_GPU_REG_RB_COLOR_INFO, gr::XE_GPU_REG_RB_COLOR1_INFO,
                                             gr::XE_GPU_REG_RB_COLOR2_INFO, gr::XE_GPU_REG_RB_COLOR3_INFO};
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t info = r[kInfoColor[i]];
    const int32_t bias = int32_t(info << 6) >> 26;
    shared[i] = uint32_t(bias) << 23;
  }
  shared[122] = vmin;
  if (!(r[gr::XE_GPU_REG_PA_SU_VTX_CNTL] & 0x1)) {
    const float half[2] = {1.0f / viewport[2], -1.0f / std::abs(viewport[3])};
    std::memcpy(&shared[66], half, sizeof(half));
  }
  std::memcpy(&shared[70], ndc, sizeof(float) * 4);
  const bool clip_space_def = (r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL] >> 19) & 0x1;
  const bool no_clip = (r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL] >> 16) & 0x1;
  const float zscale = (no_clip || clip_space_def) ? 1.0f : 0.5f;
  const float zoffset = (no_clip || clip_space_def) ? 0.0f : 0.5f;
  std::memcpy(&shared[123], &zscale, sizeof(zscale));
  std::memcpy(&shared[127], &zoffset, sizeof(zoffset));
  std::copy(input.remap.begin(), input.remap.end(), shared + 74);
  shared[124] = gamma_masks[0];
  shared[125] = gamma_masks[1];
}

VkBlendFactor GuestBlendFactor(uint32_t factor) {
  switch (factor) {
    case 1: return VK_BLEND_FACTOR_ONE;
    case 4: return VK_BLEND_FACTOR_SRC_COLOR;
    case 5: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 6: return VK_BLEND_FACTOR_SRC_ALPHA;
    case 7: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 8: return VK_BLEND_FACTOR_DST_COLOR;
    case 9: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 10: return VK_BLEND_FACTOR_DST_ALPHA;
    case 11: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 12: return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case 13: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case 14: return VK_BLEND_FACTOR_CONSTANT_ALPHA;
    case 15: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    case 16: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    default: return VK_BLEND_FACTOR_ZERO;
  }
}

VkBlendOp GuestBlendOp(uint32_t op) {
  switch (op) {
    case 1: return VK_BLEND_OP_SUBTRACT;
    case 2: return VK_BLEND_OP_MIN;
    case 3: return VK_BLEND_OP_MAX;
    case 4: return VK_BLEND_OP_REVERSE_SUBTRACT;
    default: return VK_BLEND_OP_ADD;
  }
}

}  // namespace

bool VulkanT3dotmRenderer::Dibujar(const rex::x360::PeticionDibujo& p) {
  if (!initialized_ || !pipelines_ || !descriptor_pool_ || !commands_ || !memory_ || !p.vs ||
      !p.registros) {
    return false;
  }
  static uint64_t draws_done = 0;

  const uint32_t* r = p.registros;
  const uint32_t draw_initiator = r[gr::XE_GPU_REG_VGT_DRAW_INITIATOR];
  const uint32_t primitive = draw_initiator & 0x3F;
  const uint32_t count = draw_initiator >> 16;
  const uint32_t source = (draw_initiator >> 6) & 0x3;
  const bool indices32 = (draw_initiator >> 11) & 0x1;
  const uint32_t entry_color_info = r[gr::XE_GPU_REG_RB_COLOR_INFO];
  // v166: v165 proved the 8-draw batch reintroduces the MMU fault (frame ~1147, the
  // cutscene/animation phase). Restore the proven-safe v152 per-draw isolation first.
  static bool isolate_after_quadlist = false;
  // v181: skip output-less draws ONLY once the baseline per-draw isolation is already active.
  // v179 skipped before that and changed the batch64 membership/timing -> MMU at frame455.
  // v180 proved this later point stable, but its real-depth branch lost gameplay scenes; v181
  // returns to v175's depth ALWAYS that renders all scenes, keeping just this measured skip.
  const bool v181_isolated_before_draw = isolate_after_quadlist;
  if (primitive == 13) {
    isolate_after_quadlist = true;
    ++debug_quad_entries_;
    if (debug_quad_entries_ <= 16) {
      REXLOG_INFO("[t3dotm_vk] prim13 entry: count {} source {} ps {} vs {} C0 {:03X}f{} pitch {} "
                  "mask {:X}",
                  count, source, p.ps ? "yes" : "no", p.vs ? "yes" : "no",
                  entry_color_info & 0xFFF, (entry_color_info >> 16) & 0xF,
                  r[gr::XE_GPU_REG_RB_SURFACE_INFO] & 0x3FFF,
                  r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF);
    }
  }
  if ((entry_color_info & 0xFFF) == 0x3C2) {
    ++debug_3c2_entries_;
    const uint32_t entry_pitch = r[gr::XE_GPU_REG_RB_SURFACE_INFO] & 0x3FFF;
    if (entry_pitch == 1040 && ((entry_color_info >> 16) & 0xF) == 3) {
      ++debug_3c2_1040_entries_;
      const uint32_t entry_mask = r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF;
      if (entry_mask) {
        ++debug_3c2_1040_color_entries_;
        static uint64_t color_last_vs = 0, color_last_ps = 0;
        static uint32_t color_shader_changes = 0;
        if (p.vs && p.ps &&
            (p.vs->huella != color_last_vs || p.ps->huella != color_last_ps)) {
          color_last_vs = p.vs->huella;
          color_last_ps = p.ps->huella;
          if (++color_shader_changes <= 64) {
            REXLOG_INFO("[t3dotm_vk] 3C2g3 1040 COLOR shader change {}: vs {:016X} ps {:016X} "
                        "primitive {} count {} source {}",
                        color_shader_changes, p.vs->huella, p.ps->huella, primitive, count,
                        source);
          }
        }
        if (debug_3c2_1040_color_entries_ <= 16) {
          REXLOG_INFO("[t3dotm_vk] 3C2g3 1040 MASKED draw entry: mask {:X} primitive {} count {} "
                      "source {} ps {} vs {}",
                      entry_mask, primitive, count, source, p.ps ? "yes" : "no",
                      p.vs ? "yes" : "no");
        }
      }
      if (debug_3c2_1040_entries_ <= 16) {
        REXLOG_INFO("[t3dotm_vk] 3C2g3 1040 draw entry: primitive {} count {} source {} ps {} vs {} "
                    "pitch {} fmt {}",
                    primitive, count, source, p.ps ? "yes" : "no", p.vs ? "yes" : "no",
                    entry_pitch, (entry_color_info >> 16) & 0xF);
      }
    } else if (debug_3c2_entries_ <= 12) {
      REXLOG_INFO("[t3dotm_vk] 3C2 other draw entry: pitch {} fmt {} primitive {} count {} source {} ps {}",
                  entry_pitch, (entry_color_info >> 16) & 0xF, primitive, count, source,
                  p.ps ? "yes" : "no");
    }
  }
  if (count == 0 || source == uint32_t(gx::SourceSelect::kImmediate) || !p.ps) {
    return true;  // no pixel shader / nothing to draw in this first color-only bring-up

  }
  VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkBool32 primitive_restart = VK_FALSE;
  switch (primitive) {
    case 1: topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; break;
    case 2: topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; break;
    case 3: topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; primitive_restart = VK_TRUE; break;
    case 4: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
    case 5: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN; primitive_restart = VK_TRUE; break;
    case 6: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; primitive_restart = VK_TRUE; break;
    case 8: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
    case 13: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
    default:
      REXLOG_WARN("[t3dotm_vk] Dibujar: guest primitive {} not supported yet (C0 {:03X}f{})",
                  primitive, entry_color_info & 0xFFF, (entry_color_info >> 16) & 0xF);
      return false;
  }
  std::string error;
  // v150 diagnostic: the first cutscene QuadList draws (to 1E1g12) precede the MMU fault.
  // Flush everything before and after each primitive13 draw so the log proves whether the
  // device loss happens on a QuadList submission itself or later on ordinary geometry.
  if (primitive == 13 && commands_->recording()) {
    if (!commands_->Flush(error)) {
      REXLOG_ERROR("[t3dotm_vk] prim13 pre-flush failed: {}", error);
      return false;
    }
    descriptor_pool_->Reset();
    T3dotmVkReleaseFrameDrawResources();
    REXLOG_INFO("[t3dotm_vk] prim13 pre-flush ok (frame {}, target {:03X}f{})", frame_index_,
                entry_color_info & 0xFFF, (entry_color_info >> 16) & 0xF);
  }
  T3dotmVkVertexInput vertex_input;
  if (!BuildT3dotmVkVertexInput(*p.vs, p.vs_microcodigo, vertex_input, error)) {
    REXLOG_WARN("[t3dotm_vk] Dibujar: vertex input failed: {}", error);
    return false;
  }
  const bool rectangle_list = primitive == 8;
  T3dotmVkRectangleCache::Variant* rectangle_variant = nullptr;
  const rex::x360::EntradaShader* draw_vs = p.vs;
  if (rectangle_list) {
    if (count % 3 != 0 || !rectangles_ || !rectangles_->Get(*p.vs, vertex_input)) {
      REXLOG_WARN("[t3dotm_vk] Dibujar: RectangleList unsupported (count {}, VS {:016X})", count,
                  p.vs->huella);
      return false;
    }
    rectangle_variant = rectangles_->Get(*p.vs, vertex_input);
  }
  uint32_t rectangles = rectangle_list ? count / 3 : 0;
  uint32_t index_count = count;
  // v147: Xenos QuadList (primitive 13). deko RenderDk draws it natively as DkPrimitive_Quads;
  // Vulkan has no quad-list topology. Convert each group of 4 indices v0,v1,v2,v3 into the two
  // triangles (v0,v1,v2) + (v0,v2,v3), the same order as Xenia's QuadListToTriangleList.
  // These draws were rejected in v143-v146 ("guest primitive 13 not supported yet") and start
  // appearing exactly when the scene/background phase starts (around the 3C2 clear).
  const bool quad_list = primitive == 13;
  const uint32_t quad_count = quad_list ? count / 4 : 0;
  if (quad_list && !quad_count) return true;

  const uint32_t pitch = r[gr::XE_GPU_REG_RB_SURFACE_INFO] & 0x3FFF;
  if (!pitch) return false;
  const uint32_t color_info = r[gr::XE_GPU_REG_RB_COLOR_INFO];
  const uint32_t guest_color_format = (color_info >> 16) & 0xF;
  if (escena_1e1g12_frame_ == frame_index_ && (color_info & 0xFFF) == 0x3D5) {
    static uint32_t scene_wait_logs = 0;
    if (scene_wait_logs++ < 16) {
      REXLOG_INFO("[t3dotm_vk] scene-wait saw 3D5f{} draw (frame {}, armed {})", guest_color_format,
                  frame_index_, falta_resuelta_escena_ ? 1 : 0);
    }
  }
  const VkFormat color_format = T3dotmVkColorRenderTargetFormat(guest_color_format);
  if (color_format == VK_FORMAT_UNDEFINED) {
    REXLOG_WARN("[t3dotm_vk] Dibujar: color target format {} unsupported", guest_color_format);
    return false;
  }
  auto* color_target = targets_->GetColorTarget(color_info & 0xFFF, guest_color_format, pitch);
  if (!color_target) {
    REXLOG_WARN("[t3dotm_vk] Dibujar: color target creation failed: {}", targets_->last_error());
    return false;
  }
  // v181: after the first QuadList v175's safe path already isolates every draw and waits for
  // it. A draw with no colour channel, no stencil and no depth write cannot change any pixel
  // (this backend has no occlusion queries). Skip only that per-draw submit, and only when the
  // isolation was active on entry. Before the QuadList all draws and batch64 boundaries stay
  // exactly as v175: skipping there changed the batching and caused MMU in v179.
  if (v181_isolated_before_draw) {
    const uint32_t v181_mask = r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF;
    const uint32_t v181_dc = r[gr::XE_GPU_REG_RB_DEPTHCONTROL];
    const bool v181_stencil_test = (v181_dc & 0x1) != 0;
    const bool v181_depth_write = ((v181_dc >> 1) & 0x1) && ((v181_dc >> 2) & 0x1);
    if (v181_mask == 0 && !v181_stencil_test && !v181_depth_write) {
      static uint64_t skipped_v181 = 0;
      ++skipped_v181;
      if (skipped_v181 == 1 || (skipped_v181 % 10000) == 0) {
        REXLOG_INFO("[t3dotm_vk] v181 skip no-output draw {} (frame {}): target {:03X} fmt {} pitch {} "
                    "prim {} count {} src {}",
                    skipped_v181, frame_index_, color_info & 0xFFF, guest_color_format, pitch,
                    primitive, count, source);
      }
      return true;
    }
  }
  // v164: v162's global depth ALWAYS made the HDR scene intermediates non-zero, but the final
  // RGBA8 present image stayed black. The only 1280x1280 color target in the log is 2D0g0;
  // follow every draw that writes it (which shader/pass, with what depth state).
  if ((color_info & 0xFFF) == 0x2D0 && pitch == 1280) {
    static uint64_t final_target_draws = 0;
    ++final_target_draws;
    // v169: this counter includes every draw reaching this point (v166/167 skip removed).
    // Log every128 (not every512) so a stop/resume cannot hide between samples.
    if (final_target_draws <= 24 || (final_target_draws % 128) == 0) {
      REXLOG_INFO("[t3dotm_vk] v164 FINAL2D0 draw {} (frame {}): fmt {} pitch {} mask {:X} prim {} "
                  "count {} src {} vs {:016X} ps {:016X} dc {:08X} sc {:08X}",
                  final_target_draws, frame_index_, guest_color_format, pitch,
                  r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF, primitive, count, source, p.vs->huella,
                  p.ps->huella, r[gr::XE_GPU_REG_RB_DEPTHCONTROL],
                  r[gr::XE_GPU_REG_PA_SU_SC_MODE_CNTL]);
    }
  }
  // v169: v168 shows 3D5g2 1040x1040 non-zero in the menu but all-zero in gameplay, while
  // HDR 1E1g12/1E1g3 are non-zero, and the gameplay transition creates NEW packed targets
  // 1E1g2 1040x1040 and 3D5g2 520x720. Survey which base actually receives colour draws in
  // each 120-frame block, and trace every 3D5g2 draw (any pitch/size).
  {
    static uint32_t target_color_draws[4096] = {};
    static uint32_t last_report_frame = UINT32_MAX;
    if (last_report_frame == UINT32_MAX) last_report_frame = frame_index_;
    if (frame_index_ != last_report_frame && (frame_index_ % 120) == 0) {
      std::string summary;
      for (uint32_t b = 0; b < 4096; ++b) {
        if (target_color_draws[b]) {
          summary += " " + std::to_string(b) + "=" + std::to_string(target_color_draws[b]);
        }
      }
      REXLOG_INFO("[t3dotm_vk] v170 color-draw counts (maskF) frames {}..{}:{}", last_report_frame,
                  frame_index_, summary);
      std::memset(target_color_draws, 0, sizeof(target_color_draws));
      last_report_frame = frame_index_;
    }
    if ((r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF) != 0) {
      ++target_color_draws[color_info & 0xFFF];
    }
  }
  if ((color_info & 0xFFF) == 0x3D5 && guest_color_format == 2) {
    static uint64_t target_3d5_draws = 0;
    ++target_3d5_draws;
    if (target_3d5_draws <= 24 || (target_3d5_draws % 32) == 0) {
      REXLOG_INFO("[t3dotm_vk] v170 3D5g2 draw {} (frame {}): pitch {} mask {:X} prim {} count {} "
                  "src {} vs {:016X} ps {:016X} dc {:08X} sc {:08X}",
                  target_3d5_draws, frame_index_, pitch, r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF,
                  primitive, count, source, p.vs->huella, p.ps->huella,
                  r[gr::XE_GPU_REG_RB_DEPTHCONTROL], r[gr::XE_GPU_REG_PA_SU_SC_MODE_CNTL]);
    }
  }
  // v144: port deko RenderDk v95's "wedge state" workaround (dibujos.cpp:1703). After the
  // bright 1E1g12 resolve, the guest sometimes does not resolve 1E1g3 (the exact 3C2 scene copy)
  // into the same 1040x592 temp before the 3D5f2 draw; 3D5f2 then samples the bright 1E1g12
  // content as its scene input and produces a white wedge / missing menu background. Re-do the
  // normal scene resolve from the 1E1g3 render target into that resolved temp, only when missing.
  if (falta_resuelta_escena_ && escena_1e1g12_frame_ == frame_index_ &&
      (color_info & 0xFFF) == 0x3D5 && guest_color_format == 2) {
    T3dotmVkRenderTarget* escena_target = targets_->GetColorTarget(0x1E1, 3, 1040);
    T3dotmVkResolvedTexture* escena_resolved = resolved_ ? resolved_->Find(escena_1e1g12_base_) : nullptr;
    if (escena_target && escena_resolved && escena_resolved->written && resolve_copy_) {
      VkDescriptorSet copy_set =
          descriptor_pool_->Allocate(resolve_copy_->descriptor_set_layout());
      if (copy_set) {
        const bool injected =
            resolve_copy_->Record(escena_target->image, 0, 0, 1040, 592, escena_resolved->image,
                                  0, 0, 1.0f, commands_.get(), copy_set, error);
        if (injected) {
          escena_resolved->written = true;
          ++escena_resolved->image.version;
          ++escena_resuelta_inyectada_;
          if (escena_resuelta_inyectada_ <= 8 || (frame_index_ % 120) == 0) {
            REXLOG_INFO("[t3dotm_vk] injected missing 1E1g3->{:08X} scene resolve before 3D5f2 "
                        "(frame {}, total {})",
                        escena_1e1g12_base_, frame_index_, escena_resuelta_inyectada_);
          }
        } else {
          REXLOG_WARN("[t3dotm_vk] injected scene resolve record failed: {}", error);
        }
      } else {
        REXLOG_WARN("[t3dotm_vk] injected scene resolve descriptor allocation failed");
      }
    } else {
      static bool warned_scene_target = false;
      if (!warned_scene_target) {
        warned_scene_target = true;
        REXLOG_WARN("[t3dotm_vk] injected scene resolve skipped (target/resolved missing)");
      }
    }
    falta_resuelta_escena_ = false;
  }
  const uint32_t depth_control = r[gr::XE_GPU_REG_RB_DEPTHCONTROL];
  const bool depth_used = (depth_control & 0x3) != 0;
  T3dotmVkRenderTarget* depth_target = nullptr;
  if (depth_used) {
    const uint32_t info = r[gr::XE_GPU_REG_RB_DEPTH_INFO];
    depth_target = targets_->GetDepthTarget(info & 0xFFF, (info >> 16) & 0x1, pitch);
    if (!depth_target) {
      REXLOG_WARN("[t3dotm_vk] Dibujar: depth target creation failed: {}", targets_->last_error());
      return false;
    }
  }
  float viewport_data[6], ndc[4];
  VkRect2D scissor{};
  if (!ComputeViewport(r, color_target->pitch, color_target->height, viewport_data, ndc, scissor)) {
    REXLOG_WARN("[t3dotm_vk] Dibujar: degenerate viewport/scissor in first draw");
    return false;
  }
  // v171: v170 showed 3D5g2 1040 contains ONLY row y=591 (the last row of the 1040x592
  // viewport) after the gameplay transition, while HDR 3C2/1E1 remain full. Log the actual
  // computed viewport/scissor and VTE/clip/window registers for 3D5g2 draws to distinguish
  // an off-screen/mis-sized transform from the game intentionally drawing a bottom UI line.
  if ((color_info & 0xFFF) == 0x3D5 && guest_color_format == 2) {
    static uint64_t target_3d5_view_logs = 0;
    ++target_3d5_view_logs;
    if (target_3d5_view_logs <= 24 || (target_3d5_view_logs % 64) == 0) {
      REXLOG_INFO("[t3dotm_vk] v171 3D5 state {} (frame {}): pitch {} prim {} count {} mask {:X} "
                  "vp {:.2f},{:.2f} {:.2f}x{:.2f} z {:.4f}..{:.4f} scis {}x{}+{},{} "
                  "ndc {:.5f},{:.5f} clip {:08X} vte {:08X} win {:08X} tl {:08X} br {:08X}",
                  target_3d5_view_logs, frame_index_, pitch, primitive, count,
                  r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF, viewport_data[0], viewport_data[1],
                  viewport_data[2], viewport_data[3], viewport_data[4], viewport_data[5],
                  scissor.extent.width, scissor.extent.height, scissor.offset.x, scissor.offset.y,
                  ndc[0], ndc[1], r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL],
                  r[gr::XE_GPU_REG_PA_CL_VTE_CNTL], r[gr::XE_GPU_REG_PA_SC_WINDOW_OFFSET],
                  r[gr::XE_GPU_REG_PA_SC_WINDOW_SCISSOR_TL],
                  r[gr::XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR]);
    }
  }
  if ((color_info & 0xFFF) == 0x3C2 && guest_color_format == 3 && color_target->pitch == 1040 &&
      debug_3c2_1040_entries_ <= 16) {
    REXLOG_INFO("[t3dotm_vk] 3C2g3 1040 draw state: vp {:.1f},{:.1f} {:.1f}x{:.1f} scissor {}x{}+{},{} "
                "mask {:X} sc {:08X} dc {:08X} blend {:08X} cc {:08X} vs {:016X} ps {:016X}",
                viewport_data[0], viewport_data[1], viewport_data[2], viewport_data[3],
                scissor.extent.width, scissor.extent.height, scissor.offset.x, scissor.offset.y,
                r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF, r[gr::XE_GPU_REG_PA_SU_SC_MODE_CNTL],
                r[gr::XE_GPU_REG_RB_DEPTHCONTROL], r[gr::XE_GPU_REG_RB_BLENDCONTROL0],
                r[gr::XE_GPU_REG_RB_COLORCONTROL], p.vs->huella, p.ps->huella);
  }
  if ((color_info & 0xFFF) == 0x3C2 && guest_color_format == 3 && color_target->pitch == 1040 &&
      (r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF) != 0 &&
      debug_3c2_1040_color_entries_ <= 16) {
    REXLOG_INFO("[t3dotm_vk] 3C2g3 1040 COLOR state: vp {:.1f},{:.1f} {:.1f}x{:.1f} scissor "
                "{}x{}+{},{} mask {:X} sc {:08X} dc {:08X} blend {:08X} cc {:08X} vs {:016X} "
                "ps {:016X}",
                viewport_data[0], viewport_data[1], viewport_data[2], viewport_data[3],
                scissor.extent.width, scissor.extent.height, scissor.offset.x, scissor.offset.y,
                r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF, r[gr::XE_GPU_REG_PA_SU_SC_MODE_CNTL],
                r[gr::XE_GPU_REG_RB_DEPTHCONTROL], r[gr::XE_GPU_REG_RB_BLENDCONTROL0],
                r[gr::XE_GPU_REG_RB_COLORCONTROL], p.vs->huella, p.ps->huella);
    REXLOG_INFO("[t3dotm_vk] 3C2g3 1040 COLOR depth: zrange {:.4f}..{:.4f} info {:08X} attached {} "
                "pitch {} height {}",
                viewport_data[4], viewport_data[5], r[gr::XE_GPU_REG_RB_DEPTH_INFO],
                depth_target ? 1 : 0, depth_target ? depth_target->pitch : 0,
                depth_target ? depth_target->height : 0);
  }
  uint32_t shared[128];
  uint32_t ps_spec = 0;
  // vmin is filled after the vertex range is known; write the rest first into a temporary.
  std::memset(shared, 0, sizeof(shared));
  const uint32_t sc_mode = r[gr::XE_GPU_REG_PA_SU_SC_MODE_CNTL];
  const uint32_t vmin_offset = r[gr::XE_GPU_REG_VGT_INDX_OFFSET] & 0xFFFFFF;
  const bool allows_restart = primitive == 3 || primitive == 5 || primitive == 6;
  const bool restart = allows_restart && ((sc_mode >> 21) & 0x1);

  uint32_t vmin = UINT32_MAX, vmax = 0;
  bool indexed = source == uint32_t(gx::SourceSelect::kDMA);
  std::unique_ptr<FirstDrawResources> resources_holder = std::make_unique<FirstDrawResources>();
  FirstDrawResources& resources = *resources_holder;
  resources.device = device_;
  if (indexed) {
    const uint32_t dma_size = r[gr::XE_GPU_REG_VGT_DMA_SIZE];
    const uint32_t dma_base = r[gr::XE_GPU_REG_VGT_DMA_BASE] & ~uint32_t(indices32 ? 3 : 1);
    const auto endian = static_cast<gx::Endian>(dma_size >> 30);
    const uint32_t bytes_per_index = indices32 ? 4 : 2;
    if (count > (dma_size & 0xFFFFFF)) {
      REXLOG_WARN("[t3dotm_vk] Dibujar: indexed draw size larger than VGT_DMA_SIZE");
      return false;
    }
    const uint8_t* index_data = memory_->TranslatePhysical(dma_base & 0x1FFFFFFF);
    if (!index_data) {
      REXLOG_WARN("[t3dotm_vk] Dibujar: indexed draw DMA base not mapped");
      return false;
    }
    const uint32_t restart_index = r[gr::XE_GPU_REG_VGT_MULTI_PRIM_IB_RESET_INDX] & 0xFFFFFF;
    const uint32_t index_output_count = quad_list ? quad_count * 6 : count;
    if (!AcquireT3dotmVkHostBuffer(device_, VkDeviceSize(index_output_count) * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                resources.indices, error)) {
      REXLOG_WARN("[t3dotm_vk] Dibujar: index buffer: {}", error);
      return false;
    }
    auto* out = static_cast<uint32_t*>(resources.indices.mapped);
    std::vector<uint32_t> decoded(count);
    for (uint32_t i = 0; i < count; ++i) {
      uint32_t v;
      if (indices32) {
        uint32_t raw;
        std::memcpy(&raw, index_data + size_t(i) * 4, 4);
        v = gx::GpuSwap(raw, endian) & 0xFFFFFF;
      } else {
        uint16_t raw;
        std::memcpy(&raw, index_data + size_t(i) * 2, 2);
        v = gx::GpuSwap(raw, endian);
      }
      if (restart && v == restart_index) {
        decoded[i] = UINT32_MAX;
        continue;
      }
      v = (v + vmin_offset) & 0xFFFFFF;
      decoded[i] = v;
      vmin = std::min(vmin, v);
      vmax = std::max(vmax, v);
    }
    if (vmin > vmax) return true;
    if (quad_list) {
      for (uint32_t q = 0; q < quad_count; ++q) {
        const uint32_t v0 = decoded[q * 4 + 0], v1 = decoded[q * 4 + 1];
        const uint32_t v2 = decoded[q * 4 + 2], v3 = decoded[q * 4 + 3];
        // v149: the vertex streams were uploaded starting at vmin, so indexed draws must
        // address vertices relative to vmin. (Previously the absolute index was used with a
        // vmin-based buffer, shifting every indexed draw with vmin != 0 and potentially
        // reading outside the allocation -> the recurring GPU MMU faults.)
        out[q * 6 + 0] = v0 - vmin;
        out[q * 6 + 1] = v1 - vmin;
        out[q * 6 + 2] = v2 - vmin;
        out[q * 6 + 3] = v0 - vmin;
        out[q * 6 + 4] = v2 - vmin;
        out[q * 6 + 5] = v3 - vmin;
      }
      index_count = quad_count * 6;
    } else if (!rectangle_list) {
      for (uint32_t i = 0; i < count; ++i) {
        if (decoded[i] != UINT32_MAX) decoded[i] -= vmin;
      }
      std::memcpy(out, decoded.data(), size_t(count) * 4);
    } else {
      // RectangleList expansion below needs the absolute guest indices (it re-bases each
      // corner itself into the vmin-based vertex streams).
      std::memcpy(out, decoded.data(), size_t(count) * 4);
    }
  } else {
    vmin = vmin_offset;
    vmax = vmin + count - 1;
    if (quad_list) {
      const uint32_t index_output_count = quad_count * 6;
      if (index_output_count &&
          !AcquireT3dotmVkHostBuffer(device_, VkDeviceSize(index_output_count) * 4,
                                  VK_BUFFER_USAGE_INDEX_BUFFER_BIT, resources.indices, error)) {
        REXLOG_WARN("[t3dotm_vk] Dibujar: QuadList index buffer: {}", error);
        return false;
      }
      auto* out = static_cast<uint32_t*>(resources.indices.mapped);
      for (uint32_t q = 0; q < quad_count; ++q) {
        const uint32_t v0 = q * 4 + 0, v1 = q * 4 + 1;
        const uint32_t v2 = q * 4 + 2, v3 = q * 4 + 3;
        out[q * 6 + 0] = v0;
        out[q * 6 + 1] = v1;
        out[q * 6 + 2] = v2;
        out[q * 6 + 3] = v0;
        out[q * 6 + 4] = v2;
        out[q * 6 + 5] = v3;
      }
      indexed = true;
      index_count = index_output_count;
    }
  }
  if (vmax - vmin >= (1u << 20)) {
    REXLOG_WARN("[t3dotm_vk] Dibujar: vertex range too large");
    return false;
  }
  const uint32_t vertices = vmax - vmin + 1;
  if (primitive == 13 && debug_quad_entries_ <= 16) {
    REXLOG_INFO("[t3dotm_vk] prim13 range: vmin {} vmax {} vertices {} index_count {} indexed {} "
                "quad {} source {}",
                vmin, vmax, vertices, index_count, indexed ? 1 : 0, quad_list ? 1 : 0, source);
  }
  if ((color_info & 0xFFF) == 0x3C2 && guest_color_format == 3 && color_target->pitch == 1040 &&
      (r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF) != 0 &&
      debug_3c2_1040_color_entries_ <= 16) {
    REXLOG_INFO("[t3dotm_vk] 3C2g3 1040 COLOR range: vmin {} vmax {} vertices {} index_count {} "
                "indexed {} quad {}",
                vmin, vmax, vertices, index_count, indexed ? 1 : 0, quad_list ? 1 : 0);
  }

  for (uint32_t b = 0; b < vertex_input.binding_count; ++b) {
    const auto& binding = vertex_input.bindings[b];
    const uint32_t d0 = r[rex::x360::kRegFetch + binding.fetch_slot * 2];
    const uint32_t d1 = r[rex::x360::kRegFetch + binding.fetch_slot * 2 + 1];
    if ((d0 & 0x3) != uint32_t(gx::FetchConstantType::kVertex)) {
      REXLOG_WARN("[t3dotm_vk] Dibujar: vertex fetch constant {} is not a vertex fetch", binding.fetch_slot);
      return false;
    }
    const uint64_t address = uint64_t(d0 & 0x1FFFFFFC);
    const uint64_t available = uint64_t((d1 >> 2) & 0xFFFFFF) * 4;
    const uint32_t stride = binding.stride;
    uint64_t start = 0, needed = 0;
    uint64_t requested = 0;
    if (stride) {
      start = uint64_t(vmin) * stride;
      requested = uint64_t(vertices) * stride;
      needed = requested;
      if (start + requested > available) {
        static uint32_t clamped_logs = 0;
        if (clamped_logs++ < 16) {
          REXLOG_WARN("[t3dotm_vk] Dibujar: vertex stream {} clamped: requested {} bytes, start {}, "
                      "available {} (target {:03X}f{}, prim {}, vmin {}, vertices {})",
                      b, start + needed, start, available, color_info & 0xFFF, guest_color_format,
                      primitive, vmin, vertices);
        }
        needed = available > start ? (available - start) / stride * stride : 0;
      }
    } else {
      uint64_t span = 0;
      for (const T3dotmVkVertexAttribute& a : vertex_input.attributes) {
        if (a.present && a.binding == b) span = std::max<uint64_t>(span, uint64_t(a.offset) + 16);
      }
      if (!span) span = 16;
      if (span > available) {
        static uint32_t clamped_span_logs = 0;
        if (clamped_span_logs++ < 8) {
          REXLOG_WARN("[t3dotm_vk] Dibujar: stride0 vertex stream {} clamped: requested {} > "
                      "available {} (target {:03X}f{}, prim {})",
                      b, span, available, color_info & 0xFFF, guest_color_format, primitive);
        }
      }
      requested = span;
      needed = std::min(span, available);
    }
    if (!needed || address + start + needed > rex::x360::kMemoriaFisica) {
      REXLOG_WARN("[t3dotm_vk] Dibujar: vertex stream {} has no valid bytes", b);
      return false;
    }
    const uint8_t* guest = memory_->TranslatePhysical(uint32_t(address + start));
    if (!guest) {
      REXLOG_WARN("[t3dotm_vk] Dibujar: vertex stream {} guest pointer is null", b);
      return false;
    }
    if (rectangle_variant && stride) {
      const uint64_t expanded_bytes = uint64_t(rectangles) * 18 * stride;
      if (!expanded_bytes || expanded_bytes > UINT32_MAX ||
          !AcquireT3dotmVkHostBuffer(device_, expanded_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                  resources.vertices[b], error)) {
        REXLOG_WARN("[t3dotm_vk] Dibujar: RectangleList expanded buffer: {}", error);
        return false;
      }
      uint8_t* destination = static_cast<uint8_t*>(resources.vertices[b].mapped);
      const uint32_t* converted_indices =
          indexed ? static_cast<const uint32_t*>(resources.indices.mapped) : nullptr;
      for (uint32_t q = 0; q < rectangles; ++q) {
        for (uint32_t c = 0; c < 3; ++c) {
          const uint32_t position = q * 3 + c;
          const uint32_t guest_index =
              indexed ? converted_indices[position] : vmin_offset + position;
          if ((indexed && guest_index == UINT32_MAX) || guest_index < vmin ||
              guest_index > vmax) {
            REXLOG_WARN("[t3dotm_vk] Dibujar: RectangleList corner outside vertex range");
            return false;
          }
          const uint64_t offset = uint64_t(guest_index - vmin) * stride;
          if (offset + stride > needed) {
            REXLOG_WARN("[t3dotm_vk] Dibujar: RectangleList corner outside its stream");
            return false;
          }
          for (uint32_t v = 0; v < 6; ++v) {
            std::memcpy(destination + (uint64_t(q) * 18 + uint64_t(v) * 3 + c) * stride,
                        guest + offset, stride);
          }
        }
      }
      // The guest records were copied raw in guest byte order: byte-swap the whole expanded
      // stream in place (CopiarVertices reads one word and writes the same word).
      const rex::x360::TrabajoCopia expansion_copy{
          destination, destination, uint32_t(expanded_bytes / 4), static_cast<gx::Endian>(d1 & 0x3)};
      rex::x360::CopiarVertices(expansion_copy);
      continue;
    }
    // v151: when the fetch constant's declared size ends before vmax, the old code shrank
    // `needed` but still drew with the original index range, so vertex shaders could read past
    // the end of this VkBuffer (a possible GPU MMU fault at newly loaded cutscene geometry).
    // Keep the full vertex-sized allocation and zero-fill the part the fetch does not cover.
    const uint64_t upload_bytes = (requested + 15) & ~uint64_t(15);
    if (!requested || upload_bytes > (64ull << 20)) {
      REXLOG_WARN("[t3dotm_vk] Dibujar: vertex stream {} full range too large ({})", b, requested);
      return false;
    }
    if (!AcquireT3dotmVkHostBuffer(device_, upload_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                resources.vertices[b], error)) {
      REXLOG_WARN("[t3dotm_vk] Dibujar: vertex buffer: {}", error);
      return false;
    }
    std::memset(resources.vertices[b].mapped, 0, size_t(upload_bytes));
    const rex::x360::TrabajoCopia copy{guest, static_cast<uint8_t*>(resources.vertices[b].mapped),
                                       uint32_t(needed / 4), static_cast<gx::Endian>(d1 & 0x3)};
    rex::x360::CopiarVertices(copy);
  }

  if (rectangle_variant) {
    vertex_input = rectangle_variant->input;
    draw_vs = &rectangle_variant->shader;
    indexed = false;
    index_count = rectangles * 6;
    vmin = 0;
    vmax = index_count - 1;
  }
  FillSharedConstants(p, vertex_input, vmin, viewport_data, ndc, resolved_.get(), shared, ps_spec);
  // FillSharedConstants is called above only after vmin is known; it writes vmin itself.
  if (!AcquireT3dotmVkHostBuffer(device_, kUboBytesAllSlots, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                              resources.uniform_slots, error)) {
    REXLOG_WARN("[t3dotm_vk] Dibujar: UBO buffer: {}", error);
    return false;
  }
  std::memcpy(resources.uniform_slots.mapped, r + rex::x360::kRegConstantesVs, kUboBytesVs);
  std::memcpy(static_cast<uint8_t*>(resources.uniform_slots.mapped) + kUboBytesVs,
              r + rex::x360::kRegConstantesPs, kUboBytesPs);
  std::memcpy(static_cast<uint8_t*>(resources.uniform_slots.mapped) + kUboBytesVs + kUboBytesPs,
              shared, kUboBytesShared);
  if (!EnsurePersistentDraw(device_, error)) {
    REXLOG_WARN("[t3dotm_vk] Dibujar: persistent dummy resources: {}", error);
    return false;
  }

  VkDescriptorSet sets[5];
  sets[0] = descriptor_pool_->Allocate(layouts_->textures);
  sets[1] = descriptor_pool_->Allocate(layouts_->samplers);
  sets[2] = descriptor_pool_->Allocate(layouts_->globals);
  sets[3] = descriptor_pool_->Allocate(layouts_->empty_set3);
  sets[4] = descriptor_pool_->Allocate(layouts_->uniforms);
  if (!sets[0] || !sets[1] || !sets[2] || !sets[3] || !sets[4]) {
    REXLOG_WARN("[t3dotm_vk] Dibujar: descriptor set allocation failed");
    return false;
  }
  VkDescriptorImageInfo images[12];
  VkDescriptorImageInfo samplers[12];
  VkImageView sampled_views[12];
  VkSampler sampled_samplers[12];
  for (auto& view : sampled_views) view = g_persistent_draw.dummy.view;
  for (auto& sampler : sampled_samplers) sampler = g_persistent_draw.sampler;
  if (p.ps && textures_) {
    for (const rex::x360::SamplerShader& sampler : p.ps->samplers) {
      if (sampler.registro >= 12) continue;
      const uint32_t* fetch = r + rex::x360::kRegFetch + uint32_t(sampler.registro) * 6;
      VkImageView view = nullptr;
      // RenderDk::PrepararTextura first checks whether this fetch points to a resolved render
      // target (the menu / scene post-process chain samples these). The guest bytes are not
      // written for such a texture, so reading guest memory (v133/v134) yielded black.
      const bool wants_volume = sampler.tipo == 8 || sampler.tipo == 13;
      const bool wants_cube = sampler.tipo == 9 || sampler.tipo == 14;
      if (resolved_ && !wants_volume && !wants_cube) {
        const uint32_t fetch_base = ((fetch[1] >> 12) << 12) & 0x1FFFFFFF;
        T3dotmVkResolvedTexture* rt = resolved_->Find(fetch_base);
        if (rt && rt->written && !rt->depth) {
          if (commands_->Begin(error)) {
            T3dotmVkCmdTransitionImage(device_, commands_->command_buffer(), rt->image,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            // v142: RenderDk::PrepararTextura calls VistaDe(*resuelta, swizzle,
            // rb_swap ? BGRA : RGBA) for resolved textures too. Using the raw identity image.view
            // ignored the fetch swizzle (a missing menu-background candidate).
            const uint32_t guest_swizzle = (fetch[3] >> 1) & 0xFFF;
            const uint32_t fetch_width = (fetch[2] & 0x1FFF) + 1;
            const uint32_t fetch_height = ((fetch[2] >> 13) & 0x1FFF) + 1;
            view = resolved_->GetSwizzledView(*rt, guest_swizzle, error);
            static uint32_t resolved_sampler_logs = 0;
            if (resolved_sampler_logs++ < 8) {
              REXLOG_INFO("[t3dotm_vk] sampler {} usa resuelta {:08X} {}x{} fmt {} rb_swap {} "
                          "swizzle {:03X} view {} fetch {}x{}",
                          sampler.registro, fetch_base, rt->width, rt->height,
                          rt->guest_format, rt->rb_swap ? 1 : 0, guest_swizzle,
                          view ? "ok" : "failed", fetch_width, fetch_height);
            }
          }
        }
      }
      if (!view) {
        view = textures_->GetOrCreateView(fetch, commands_.get(), error, sampler.tipo);
      }
      if (view) {
        sampled_views[sampler.registro] = view;
        if (VkSampler state = textures_->GetSamplerForFetch(fetch)) {
          sampled_samplers[sampler.registro] = state;
        }
      } else if (wants_volume) {
        // Separate null Texture3D (Renut's kNullTexture3DSlot): never a 2D view for a
        // Texture3D sampler, even when its fetch is invalid.
        sampled_views[sampler.registro] = g_persistent_draw.dummy3d.view;
      }
    }
  }
  for (auto& info : images) {
    const size_t index = size_t(&info - images);
    info = {sampled_samplers[index], sampled_views[index],
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  }
  for (auto& info : samplers) {
    const size_t index = size_t(&info - samplers);
    info = {sampled_samplers[index], VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
  }
  VkDescriptorBufferInfo globals_info{g_persistent_draw.globals.buffer, 0, 16};
  VkDescriptorBufferInfo ubo_info[3] = {
      {resources.uniform_slots.buffer, 0, kUboBytesVs},
      {resources.uniform_slots.buffer, kUboBytesVs, kUboBytesPs},
      {resources.uniform_slots.buffer, kUboBytesVs + kUboBytesPs, kUboBytesShared}};
  VkWriteDescriptorSet writes[4]{};
  writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[0].dstSet = sets[0]; writes[0].dstBinding = 0; writes[0].descriptorCount = 12;
  writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; writes[0].pImageInfo = images;
  writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[1].dstSet = sets[1]; writes[1].dstBinding = 0; writes[1].descriptorCount = 12;
  writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER; writes[1].pImageInfo = samplers;
  writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[2].dstSet = sets[2]; writes[2].dstBinding = 0; writes[2].descriptorCount = 1;
  writes[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; writes[2].pBufferInfo = &globals_info;
  writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[3].dstSet = sets[4]; writes[3].dstBinding = 0; writes[3].descriptorCount = 3;
  writes[3].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; writes[3].pBufferInfo = ubo_info;
  device_->functions().vkUpdateDescriptorSets(device_->device(), 4, writes, 0, nullptr);

  T3dotmVkPipelineDesc desc;
  desc.vs = draw_vs;
  desc.ps = p.ps;
  desc.vertex_input = vertex_input;
  desc.ps_spec = ps_spec;
  desc.topology = topology;
  desc.primitive_restart = restart ? VK_TRUE : VK_FALSE;
  desc.color_format = color_format;
  desc.depth_format = depth_target ? depth_target->image.format : VK_FORMAT_UNDEFINED;
  // Same guest bit meanings as RenderDk: depth test is bit 1, depth write needs bits 1 and 2,
  // compare is the 3-bit code in bits 4..6 (Vulkan's enum order starts at NEVER=0 like Xenos).
  desc.depth_test = ((depth_control >> 1) & 0x1) ? VK_TRUE : VK_FALSE;
  desc.depth_write = (depth_control & 0x6) == 0x6 ? VK_TRUE : VK_FALSE;
  desc.depth_compare = static_cast<VkCompareOp>((depth_control >> 4) & 0x7);
  // v192: a partial compare is not enough. Non-owner passes used ALWAYS but still had
  // depthWriteEnable=true, so they unconditionally overwrote the SAME base000/fmt1/pitch1040
  // Z surface used by the scene. The logs show a depth-writing 1E1g3 pass immediately before
  // 3C2g3 geometry (RB_DEPTH_INFO 00010000). Keep real depth only on the two geometry owners
  // 1E1g12 and 3C2g3; composite/resolve passes (including 1E1g3) keep ALWAYS for visible color
  // but must not write the shared Z buffer.
  const bool v192_scene_depth_owner =
      ((color_info & 0xFFF) == 0x1E1 && guest_color_format == 12 && color_target->pitch == 1040) ||
      ((color_info & 0xFFF) == 0x3C2 && guest_color_format == 3 && color_target->pitch == 1040);
  if (!desc.depth_write || !v192_scene_depth_owner) {
    desc.depth_compare = VK_COMPARE_OP_ALWAYS;
  }
  if (desc.depth_write && !v192_scene_depth_owner) {
    static uint64_t suppressed_depth_writes = 0;
    ++suppressed_depth_writes;
    if (suppressed_depth_writes <= 12 || suppressed_depth_writes % 10000 == 0) {
      const uint32_t depth_info = r[gr::XE_GPU_REG_RB_DEPTH_INFO];
      REXLOG_INFO("[v192] suppress non-owner Z write {}: color {:03X}g{} pitch {} depth {:03X}f{} "
                  "pitch {} dc {:08X}; color remains ALWAYS",
                  suppressed_depth_writes, color_info & 0xFFF, guest_color_format,
                  color_target->pitch, depth_info & 0xFFF, (depth_info >> 16) & 1,
                  depth_target ? depth_target->pitch : 0, depth_control);
    }
    desc.depth_write = VK_FALSE;
  }
  // Depth bias translation from RenderDk::Dibujar (polygon offset registers are floats; the
  // offset is in 24-bit depth units, the slope is in 1/16 units).
  float bias_scale = 0.0f;
  float bias_offset = 0.0f;
  if (primitive >= 4) {
    if (((sc_mode >> 11) & 0x1) && !(sc_mode & 0x1)) {
      bias_scale = rex::x360::Flotante(r[gr::XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_SCALE]);
      bias_offset = rex::x360::Flotante(r[gr::XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_OFFSET]);
    }
    if (((sc_mode >> 12) & 0x1) && !((sc_mode >> 1) & 0x1) && bias_scale == 0.0f &&
        bias_offset == 0.0f) {
      bias_scale = rex::x360::Flotante(r[gr::XE_GPU_REG_PA_SU_POLY_OFFSET_BACK_SCALE]);
      bias_offset = rex::x360::Flotante(r[gr::XE_GPU_REG_PA_SU_POLY_OFFSET_BACK_OFFSET]);
    }
  } else if ((sc_mode >> 13) & 0x1) {
    bias_scale = rex::x360::Flotante(r[gr::XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_SCALE]);
    bias_offset = rex::x360::Flotante(r[gr::XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_OFFSET]);
  }
  const uint32_t depth_info_for_bias = r[gr::XE_GPU_REG_RB_DEPTH_INFO];
  const float constant_bias =
      bias_offset * (((depth_info_for_bias >> 16) & 0x1) ? float(1u << 24) : float((1u << 24) - 1));
  const float slope_bias = bias_scale * (1.0f / 16.0f);
  desc.depth_bias_enable = (constant_bias != 0.0f || slope_bias != 0.0f) ? VK_TRUE : VK_FALSE;
  desc.depth_bias_constant = constant_bias;
  desc.depth_bias_slope = slope_bias;
  desc.stencil_test = (depth_control & 0x1) ? VK_TRUE : VK_FALSE;
  if (desc.stencil_test) {
    const uint32_t front_mask = r[gr::XE_GPU_REG_RB_STENCILREFMASK];
    const uint32_t back_mask = ((depth_control >> 7) & 0x1)
                                   ? r[gr::XE_GPU_REG_RB_STENCILREFMASK_BF]
                                   : front_mask;
    desc.front_stencil_fail = static_cast<VkStencilOp>((depth_control >> 11) & 0x7);
    desc.front_stencil_pass = static_cast<VkStencilOp>((depth_control >> 14) & 0x7);
    desc.front_stencil_depth_fail = static_cast<VkStencilOp>((depth_control >> 17) & 0x7);
    desc.front_stencil_compare = static_cast<VkCompareOp>((depth_control >> 8) & 0x7);
    desc.front_stencil_compare_mask = (front_mask >> 8) & 0xFF;
    desc.front_stencil_write_mask = (front_mask >> 16) & 0xFF;
    desc.front_stencil_reference = front_mask & 0xFF;
    if ((depth_control >> 7) & 0x1) {
      desc.back_stencil_compare = static_cast<VkCompareOp>((depth_control >> 20) & 0x7);
      desc.back_stencil_fail = static_cast<VkStencilOp>((depth_control >> 23) & 0x7);
      desc.back_stencil_pass = static_cast<VkStencilOp>((depth_control >> 26) & 0x7);
      desc.back_stencil_depth_fail = static_cast<VkStencilOp>((depth_control >> 29) & 0x7);
    } else {
      desc.back_stencil_compare = desc.front_stencil_compare;
      desc.back_stencil_fail = desc.front_stencil_fail;
      desc.back_stencil_pass = desc.front_stencil_pass;
      desc.back_stencil_depth_fail = desc.front_stencil_depth_fail;
    }
    desc.back_stencil_compare_mask = (back_mask >> 8) & 0xFF;
    desc.back_stencil_write_mask = (back_mask >> 16) & 0xFF;
    desc.back_stencil_reference = back_mask & 0xFF;
  }
  const bool cull_front = (sc_mode & 0x1) != 0;
  const bool cull_back = ((sc_mode >> 1) & 0x1) != 0;
  desc.cull_mode = cull_front && cull_back
                       ? VK_CULL_MODE_FRONT_AND_BACK
                       : cull_front ? VK_CULL_MODE_FRONT_BIT : cull_back ? VK_CULL_MODE_BACK_BIT
                                                                    : VK_CULL_MODE_NONE;
  desc.front_face = (sc_mode & 0x4) ? VK_FRONT_FACE_CLOCKWISE
                                     : VK_FRONT_FACE_COUNTER_CLOCKWISE;
  const uint32_t blend = r[gr::XE_GPU_REG_RB_BLENDCONTROL0] & 0x1FFF1FFF;
  const uint32_t src_c = blend & 0x1F, op_c = (blend >> 5) & 0x7, dst_c = (blend >> 8) & 0x1F;
  const uint32_t src_a = (blend >> 16) & 0x1F, op_a = (blend >> 21) & 0x7,
                 dst_a = (blend >> 24) & 0x1F;
  const bool color_direct = src_c == 1 && dst_c == 0 && op_c == 0;
  const bool alpha_direct = src_a == 1 && dst_a == 0 && op_a == 0;
  desc.blend_enable = ((((r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0x7) && !color_direct) ||
                        ((r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0x8) && !alpha_direct)))
                          ? VK_TRUE
                          : VK_FALSE;
  if (desc.blend_enable) {
    desc.src_color = GuestBlendFactor(src_c);
    desc.dst_color = GuestBlendFactor(dst_c);
    desc.color_op = GuestBlendOp(op_c);
    desc.src_alpha = GuestBlendFactor(src_a);
    desc.dst_alpha = GuestBlendFactor(dst_a);
    desc.alpha_op = GuestBlendOp(op_a);
  }
  desc.write_mask = VkColorComponentFlags(r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF);
  // v156: detailed snapshot of the known main-scene VS (same draw as deko v97 frame 1800's
  // first 3C2 draw). It lets the next log prove whether the remaining zero-depth case is
  // cull/front-face/vertex-format/vertex-range rather than reading state with no numbers.
  static uint32_t scene_detail_logs = 0;
  if ((color_info & 0xFFF) == 0x3C2 && guest_color_format == 3 && color_target->pitch == 1040 &&
      p.vs->huella == 0x1BD243D3DAD7534Aull && scene_detail_logs < 64) {
    ++scene_detail_logs;
    REXLOG_INFO("[t3dotm_vk] SCENE detail {}: vs {:016X} ps {:016X} prim {} count {} source {} vmin {} "
                "vmax {} vertices {} index_count {} indexed {} clip {:08X} vte {:08X} sc {:08X} dc "
                "{:08X} vp {:.2f},{:.2f} {:.2f}x{:.2f} z {:.4f}..{:.4f} scissor {}x{}+{},{} "
                "cull {} front {} dt {} dw {} dcmp {} colfmt {} depfmt {} attrs {} bindings {}",
                scene_detail_logs, p.vs->huella, p.ps->huella, primitive, count, source, vmin, vmax,
                vertices, index_count, indexed ? 1 : 0, r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL],
                r[gr::XE_GPU_REG_PA_CL_VTE_CNTL], r[gr::XE_GPU_REG_PA_SU_SC_MODE_CNTL],
                depth_control, viewport_data[0], viewport_data[1], viewport_data[2],
                viewport_data[3], viewport_data[4], viewport_data[5], scissor.extent.width,
                scissor.extent.height, scissor.offset.x, scissor.offset.y, uint32_t(desc.cull_mode),
                uint32_t(desc.front_face), uint32_t(desc.depth_test), uint32_t(desc.depth_write),
                uint32_t(desc.depth_compare), uint32_t(desc.color_format),
                uint32_t(desc.depth_format), vertex_input.attribute_count,
                vertex_input.binding_count);
    REXLOG_INFO("[t3dotm_vk] SCENE detail {} diag: biasEnable {} biasConst {:.6f} biasSlope {:.6f} "
                "globalsManual {} depthTest {} depthWrite {} depthCompare {}",
                scene_detail_logs, uint32_t(desc.depth_bias_enable), desc.depth_bias_constant,
                desc.depth_bias_slope,
                g_persistent_draw.globals.mapped
                    ? *static_cast<const uint32_t*>(g_persistent_draw.globals.mapped)
                    : 0u,
                uint32_t(desc.depth_test), uint32_t(desc.depth_write), uint32_t(desc.depth_compare));
    for (uint32_t a = 0; a < vertex_input.attribute_count && a < 16; ++a) {
      const T3dotmVkVertexAttribute& attr = vertex_input.attributes[a];
      if (!attr.present) continue;
      REXLOG_INFO("[t3dotm_vk] SCENE detail {} attr {}: binding {} offset {} format {}", scene_detail_logs,
                  a, attr.binding, attr.offset, uint32_t(attr.format));
    }
    for (uint32_t b = 0; b < vertex_input.binding_count; ++b) {
      REXLOG_INFO("[t3dotm_vk] SCENE detail {} binding {}: fetch_slot {} stride {}", scene_detail_logs, b,
                  vertex_input.bindings[b].fetch_slot, vertex_input.bindings[b].stride);
    }
    if (indexed && resources.indices.mapped) {
      const uint32_t* first_indices = static_cast<const uint32_t*>(resources.indices.mapped);
      REXLOG_INFO("[t3dotm_vk] SCENE detail {} indices: {} {} {} {} {} {} (indices32 {} dma_size {:08X} "
                  "endian {} vmin_offset {})", scene_detail_logs, first_indices[0], first_indices[1],
                  first_indices[2], first_indices[3], first_indices[4], first_indices[5],
                  indices32 ? 1 : 0, r[gr::XE_GPU_REG_VGT_DMA_SIZE],
                  r[gr::XE_GPU_REG_VGT_DMA_SIZE] >> 30, vmin_offset);
    }
    if (resources.vertices[0].mapped) {
      float position[3] = {};
      std::memcpy(position, resources.vertices[0].mapped, sizeof(position));
      REXLOG_INFO("[t3dotm_vk] SCENE detail {} first position: {:.6f}, {:.6f}, {:.6f}",
                  scene_detail_logs, position[0], position[1], position[2]);
      // v158: reproduce VS 1BD243...'s gl_Position math on CPU from the exact UBO/shared
      // words this draw was given, to answer the user's "off-screen?" directly. If the
      // vertices project outside the clip volume (or w <= 0), the bug is in the transform
      // inputs (UBO matrices / NDC constants); if they are inside and still no fragment
      // appears, the remaining issue is in the Vulkan raster/depth stage.
      if (vertex_input.bindings[0].stride) {
        using F4 = std::array<float, 4>;
        const auto s4 = [](F4 a, float s) { return F4{a[0] * s, a[1] * s, a[2] * s, a[3] * s}; };
        const auto add4 = [](F4 a, F4 b) { return F4{a[0] + b[0], a[1] + b[1], a[2] + b[2], a[3] + b[3]}; };
        const auto swz = [](F4 a, int x, int y, int z, int w) { return F4{a[x], a[y], a[z], a[w]}; };
        const auto as = [&](uint32_t word) { float f; std::memcpy(&f, &word, 4); return f; };
        const F4* ubo = static_cast<const F4*>(resources.uniform_slots.mapped);
        const uint32_t remap_position = shared[74];
        {
          uint32_t inside = 0, w_nonpos = 0, xy_out = 0, z_out = 0;
          F4 clip{};
          F4 first_clip{};
          for (uint32_t vi = 0; vi < vertices; ++vi) {
            const uint8_t* raw_vertex = static_cast<const uint8_t*>(resources.vertices[0].mapped) +
                                        size_t(vi) * vertex_input.bindings[0].stride;
            float pv[3] = {};
            std::memcpy(pv, raw_vertex, sizeof(pv));
            // v159: position remap is 0xE88 for this VS (lanes [0,1,2,7]), which is semantically
            // identity but != 0xFFF, so v158 skipped the CPU math. Reproduce the SPIR-V remap
            // exactly: start from the input, lane code<4 picks that input component, 4 -> 0,
            // 5 -> 1, 6/7 keep the original component; then HLSL sets position.w=1.
            const F4 raw_position{pv[0], pv[1], pv[2], 1.0f};
            F4 mapped_position = raw_position;
            for (uint32_t lane = 0; lane < 4; ++lane) {
              const uint32_t code = (remap_position >> (lane * 3)) & 7u;
              if (code < 4) mapped_position[lane] = raw_position[code];
              else if (code == 4) mapped_position[lane] = 0.0f;
              else if (code == 5) mapped_position[lane] = 1.0f;
            }
            mapped_position[3] = 1.0f;
            const F4 p = mapped_position;
            const F4 a6 = s4(ubo[6], p[0]);
            const F4 a7 = s4(swz(ubo[7], 0, 2, 1, 3), p[1]);
            const F4 a8 = s4(swz(ubo[8], 0, 3, 2, 1), p[2]);
            const F4 a9 = s4(swz(ubo[9], 0, 3, 2, 1), p[3]);
            const F4 t8 = swz(add4(a8, a9), 0, 2, 3, 1);
            const F4 t7 = swz(add4(a7, t8), 0, 2, 1, 3);
            const F4 s334 = add4(a6, t7);
            const F4 b0 = s4(swz(ubo[0], 0, 1, 3, 2), s334[0]);
            const F4 b1 = s4(swz(ubo[1], 0, 2, 1, 3), s334[1]);
            const F4 b2 = s4(swz(ubo[2], 0, 3, 2, 1), s334[2]);
            const F4 b3 = s4(swz(ubo[3], 0, 3, 2, 1), s334[3]);
            const F4 t23 = swz(add4(b2, b3), 0, 2, 3, 1);
            // v160: exact HLSL line283: both nested results end in .xzwy. v158/v159 had the
            // outer one as .xzyw, which changed y/z/w ordering; the sign of w stayed negative
            // for the first draws but the x/y/z-out statistics were not exact.
            const F4 t123 = swz(add4(b1, t23), 0, 2, 3, 1);
            const F4 s359 = add4(b0, t123);
            const float w = s359[2];
            clip[0] = s359[0] * as(shared[70]) + as(shared[72]) * w + as(shared[66]) * w;
            clip[1] = s359[1] * as(shared[71]) + as(shared[73]) * w + as(shared[67]) * w;
            clip[2] = s359[3] * as(shared[123]) + as(shared[127]) * w;
            clip[3] = w;
            if (vi == 0) first_clip = clip;
            if (!(w > 0.0f)) {
              ++w_nonpos;
            } else {
              const bool xyo = std::abs(clip[0]) > w || std::abs(clip[1]) > w;
              const bool zo = clip[2] < 0.0f || clip[2] > w;
              if (xyo) ++xy_out;
              if (zo) ++z_out;
              if (!xyo && !zo) ++inside;
            }
          }
          REXLOG_INFO("[t3dotm_vk] SCENE detail {} clip0: x {:.5f} y {:.5f} z {:.5f} w {:.5f}",
                      scene_detail_logs, first_clip[0], first_clip[1], first_clip[2],
                      first_clip[3]);
          REXLOG_INFO("[t3dotm_vk] SCENE detail {} clip stats: inside {} w_nonpos {} xy_out {} z_out {} / {}",
                      scene_detail_logs, inside, w_nonpos, xy_out, z_out, vertices);
          REXLOG_INFO("[t3dotm_vk] SCENE detail {} shared: ndc {:.4f},{:.4f},{:.4f},{:.4f} "
                      "half {:.6f},{:.6f} zscale {:.4f} zoffset {:.4f} remap_pos {:03X}",
                      scene_detail_logs, as(shared[70]), as(shared[71]), as(shared[72]),
                      as(shared[73]), as(shared[66]), as(shared[67]), as(shared[123]),
                      as(shared[127]), remap_position);
          REXLOG_INFO("[t3dotm_vk] SCENE detail {} ubo v0 {:.5f},{:.5f},{:.5f},{:.5f} | v1 {:.5f},{:.5f},"
                      "{:.5f},{:.5f} | v2 {:.5f},{:.5f},{:.5f},{:.5f} | v3 {:.5f},{:.5f},{:.5f},{:.5f}",
                      scene_detail_logs, ubo[0][0], ubo[0][1], ubo[0][2], ubo[0][3], ubo[1][0],
                      ubo[1][1], ubo[1][2], ubo[1][3], ubo[2][0], ubo[2][1], ubo[2][2],
                      ubo[2][3], ubo[3][0], ubo[3][1], ubo[3][2], ubo[3][3]);
          REXLOG_INFO("[t3dotm_vk] SCENE detail {} ubo v6 {:.5f},{:.5f},{:.5f},{:.5f} | v7 {:.5f},{:.5f},"
                      "{:.5f},{:.5f} | v8 {:.5f},{:.5f},{:.5f},{:.5f} | v9 {:.5f},{:.5f},{:.5f},{:.5f}",
                      scene_detail_logs, ubo[6][0], ubo[6][1], ubo[6][2], ubo[6][3], ubo[7][0],
                      ubo[7][1], ubo[7][2], ubo[7][3], ubo[8][0], ubo[8][1], ubo[8][2],
                      ubo[8][3], ubo[9][0], ubo[9][1], ubo[9][2], ubo[9][3]);
        }
      }
    }
  }
  const VkPipeline pipeline = pipelines_->GetOrCreate(desc, error);
  if (pipeline == VK_NULL_HANDLE) {
    REXLOG_WARN("[t3dotm_vk] Dibujar: pipeline creation failed: {}", error);
    return false;
  }

  if (!commands_->Begin(error)) {
    REXLOG_WARN("[t3dotm_vk] Dibujar: begin: {}", error);
    return false;
  }
  VkCommandBuffer cmd = commands_->command_buffer();
  if (g_persistent_draw.dummy.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
      g_persistent_draw.dummy3d.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
    VkClearColorValue white{};
    white.float32[0] = white.float32[1] = white.float32[2] = white.float32[3] = 1.0f;
    if (g_persistent_draw.dummy.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
      T3dotmVkCmdClearColorImage(device_, cmd, g_persistent_draw.dummy, white);
      T3dotmVkCmdTransitionImage(device_, cmd, g_persistent_draw.dummy,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    if (g_persistent_draw.dummy3d.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
      T3dotmVkCmdClearColorImage(device_, cmd, g_persistent_draw.dummy3d, white);
      T3dotmVkCmdTransitionImage(device_, cmd, g_persistent_draw.dummy3d,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
  }
  T3dotmVkCmdTransitionImage(device_, cmd, color_target->image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  if (depth_target) {
    T3dotmVkCmdTransitionImage(device_, cmd, depth_target->image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
  }

  VkRenderingAttachmentInfo color_attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  color_attachment.imageView = color_target->image.view;
  color_attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  color_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  color_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingAttachmentInfo depth_attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  if (depth_target) {
    depth_attachment.imageView = depth_target->image.view;
    depth_attachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depth_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  }
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering.renderArea = {{0, 0}, {color_target->pitch, color_target->height}};
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachments = &color_attachment;
  if (depth_target) {
    rendering.pDepthAttachment = &depth_attachment;
    // D24S8 also needs a stencil attachment in the dynamic-rendering pass; the pipeline's
    // stencilAttachmentFormat matches this depth format (stencil operations are still disabled).
    rendering.pStencilAttachment = &depth_attachment;
  }
  device_->functions().vkCmdBeginRendering(cmd, &rendering);
  VkViewport viewport{viewport_data[0], viewport_data[1], viewport_data[2], viewport_data[3],
                      viewport_data[4], viewport_data[5]};
  device_->functions().vkCmdSetViewport(cmd, 0, 1, &viewport);
  device_->functions().vkCmdSetScissor(cmd, 0, 1, &scissor);
  const float blend_constants[4] = {
      rex::x360::Flotante(r[gr::XE_GPU_REG_RB_BLEND_RED]),
      rex::x360::Flotante(r[gr::XE_GPU_REG_RB_BLEND_GREEN]),
      rex::x360::Flotante(r[gr::XE_GPU_REG_RB_BLEND_BLUE]),
      rex::x360::Flotante(r[gr::XE_GPU_REG_RB_BLEND_ALPHA])};
  device_->functions().vkCmdSetBlendConstants(cmd, blend_constants);
  device_->functions().vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  const uint32_t dynamic_offsets[3] = {0, 0, 0};
  device_->functions().vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                                layouts_->pipeline_layout, 0, 5, sets, 3, dynamic_offsets);
  VkBuffer vertex_buffers[16];
  VkDeviceSize vertex_offsets[16]{};
  for (uint32_t b = 0; b < vertex_input.binding_count; ++b) {
    vertex_buffers[b] = resources.vertices[b].buffer;
  }
  device_->functions().vkCmdBindVertexBuffers(cmd, 0, vertex_input.binding_count, vertex_buffers,
                                               vertex_offsets);
  if (indexed) {
    device_->functions().vkCmdBindIndexBuffer(cmd, resources.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
    device_->functions().vkCmdDrawIndexed(cmd, index_count, 1, 0, 0, 0);
  } else {
    device_->functions().vkCmdDraw(cmd, index_count, 1, 0, 0);
  }
  device_->functions().vkCmdEndRendering(cmd);
  if (!commands_->SubmitAndWait(error)) {
    REXLOG_WARN("[t3dotm_vk] Dibujar: submit: {}", error);
    return false;
  }
  g_frame_draw_resources.push_back(resources_holder.release());
  ++g_pending_draws;
  // v129: don't let a whole menu frame explode into one enormous command buffer. Flush in
  // bounded chunks: this keeps each submission short and, after waiting, lets the 1024-set
  // descriptor pool be recycled (the 6000-set pool used in v128 was needlessly huge).
  const uint32_t flush_pending = g_pending_draws;
  const uint32_t v192_batch_limit = isolate_after_quadlist ? 2u : 64u;
  if (g_pending_draws >= v192_batch_limit || primitive == 13) {
    if (!commands_->Flush(error)) {
      REXLOG_ERROR("[t3dotm_vk] Dibujar: batch flush failed: {} [target {:03X}f{} prim {} count {} "
                   "index_count {} vmin {} vmax {} indexed {} vs {:016X} ps {:016X} pending {}]",
                   error, color_info & 0xFFF, guest_color_format, primitive, count, index_count,
                   vmin, vmax, indexed ? 1 : 0, p.vs->huella, p.ps->huella, flush_pending);
      return false;
    }
    descriptor_pool_->Reset();
    T3dotmVkReleaseFrameDrawResources();  // also resets g_pending_draws
    if (flush_pending >= 64 || primitive == 13) {
      REXLOG_INFO("[t3dotm_vk] batch: flushed {} draws{} ({} live draws recorded total)",
                  flush_pending, primitive == 13 ? " [prim13 isolate]" : "", draws_done + 1);
    } else if (isolate_after_quadlist) {
      static uint64_t post_quad_batches = 0;
      ++post_quad_batches;
      if (post_quad_batches <= 8 || post_quad_batches % 120 == 0) {
        REXLOG_INFO("[v192] post-QuadList batch {}: flushed {} draws ({} total draws)",
                    post_quad_batches, flush_pending, draws_done + 1);
      }
    }
  }
  if (draws_done == 0) {
    REXLOG_INFO("[t3dotm_vk] Dibujar: FIRST REAL DRAW recorded (VS n{} {:016X}, PS n{} {:016X}, primitive {}, "
                "{} vertices {}..{}, {} bindings, indexed={}, pipeline spec {:08X}, target {}x{}, "
                "viewport {:.1f},{:.1f} {:.1f}x{:.1f}, scissor {}x{}+{},{} )",
                p.vs->numero, p.vs->huella, p.ps->numero, p.ps->huella, primitive, index_count, vmin,
                vmax, vertex_input.binding_count, indexed, ps_spec, color_target->pitch,
                color_target->height, viewport_data[0], viewport_data[1], viewport_data[2],
                viewport_data[3], scissor.extent.width, scissor.extent.height, scissor.offset.x,
                scissor.offset.y);
  }
  ++draws_done;
  if (draws_done % 120 == 0) {
    REXLOG_INFO("[t3dotm_vk] Dibujar: {} live draws recorded so far (64-draw batches)", draws_done);
  }
  if ((color_info & 0xFFF) == 0x3C2 && guest_color_format == 3) ++debug_3c2_recorded_;
  if ((color_info & 0xFFF) == 0x3C2 && guest_color_format == 3 && color_target->pitch == 1040) {
    ++debug_3c2_1040_recorded_;
  }
  if ((color_info & 0xFFF) == 0x3C2 && guest_color_format == 3 && color_target->pitch == 1040 &&
      (r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xF) != 0) {
    ++debug_3c2_1040_color_recorded_;
  }
  if (primitive == 13) ++debug_quad_recorded_;
  return true;
}

void T3dotmVkReleaseFrameDrawResources() {
  for (FirstDrawResources* resources : g_frame_draw_resources) delete resources;
  g_frame_draw_resources.clear();
  g_pending_draws = 0;
}

}  // namespace t3dotm::vk
