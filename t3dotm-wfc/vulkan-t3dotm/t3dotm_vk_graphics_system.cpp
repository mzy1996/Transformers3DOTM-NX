#include "t3dotm_vk_graphics_system.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <set>
#include <tuple>
#include <utility>

#include <rex/filesystem.h>
#include <rex/graphics/command_processor.h>
#include <rex/graphics/graphics_system.h>
#include <rex/logging.h>
#include <rex/types.h>
#include <rex/ui/vulkan/provider.h>
#include <rex/x360/decodificador.h>
#include <rex/x360/destinos.h>
#include <rex/x360/peticion.h>
#include <xxhash.h>

#include "t3dotm_vk_renderer.h"
#include "t3dotm_shader_pack.h"

namespace {

namespace gpu = rex::graphics;
using ShaderKey = std::pair<bool, uint64_t>;

// Same thin T3DOTM glue as t3dotm-wfc/switch/graphics.cpp's SwitchCommandProcessor, but the
// renderer is the new VulkanT3dotmRenderer (no deko3d). It still shares the generic Xenos command
// decoder in gpu::CommandProcessor for now; the draw/copy/swap calls go only to our object.
class VulkanT3dotmCommandProcessor final : public gpu::CommandProcessor {
 public:
  explicit VulkanT3dotmCommandProcessor(gpu::GraphicsSystem* system)
      : CommandProcessor(system, system->kernel_state()) {}

 private:
  bool SetupContext() override {
    auto* provider = static_cast<rex::ui::vulkan::VulkanProvider*>(graphics_system_->provider());
    auto* device = provider ? provider->vulkan_device() : nullptr;
    if (!device) {
      REXLOG_ERROR("T3DOTM: Vulkan T3DOTM backend has no Vulkan device");
      return false;
    }
    auto renderer = std::make_unique<t3dotm::vk::VulkanT3dotmRenderer>(device, memory_);
    std::string error;
    if (!renderer->Initialize(rex::filesystem::GetExecutableFolder() / "t3dotm-shaders.bin",
                              error)) {
      REXLOG_ERROR("T3DOTM: Vulkan T3DOTM renderer initialization failed: {}", error);
      return false;
    }
    renderer_ = std::move(renderer);
    REXLOG_INFO("T3DOTM: Vulkan T3DOTM renderer ready ({} VS + {} PS shaders, {} $Globals relocated)",
                renderer_->shader_pack()->vertex_shaders.size(),
                renderer_->shader_pack()->pixel_shaders.size(),
                renderer_->shader_pack()->relocated_global_uniforms);
    return true;
  }

  void ShutdownContext() override { renderer_.reset(); }

  void OnGammaRamp256EntryTableValueWritten() override { display_gamma_dirty_ = true; }

  void UpdateDisplayGamma(gpu::xenos::TextureFormat format) {
    if (!renderer_) return;
    const bool uses_pwl = format == gpu::xenos::TextureFormat::k_2_10_10_10 ||
                          format == gpu::xenos::TextureFormat::k_2_10_10_10_AS_16_16_16_16;
    if (uses_pwl ? !display_gamma_active_ : !display_gamma_dirty_) return;
    std::array<std::array<uint16_t, 3>, 256> ramp;
    const auto* table = gamma_ramp_256_entry_table();
    for (uint32_t i = 0; i < ramp.size(); ++i) {
      const uint16_t linear = uint16_t((i * 1023 + 127) / 255);
      const auto& entry = table[i];
      if (uses_pwl) {
        ramp[i] = {linear, linear, linear};
      } else {
        ramp[i] = {entry.color_10_red, entry.color_10_green, entry.color_10_blue};
      }
    }
    renderer_->RampaGamma(ramp);
    display_gamma_active_ = !uses_pwl;
    display_gamma_dirty_ = uses_pwl;
  }

  void IssueSwap(uint32_t frontbuffer_ptr, uint32_t width, uint32_t height) override {
    if (!renderer_ || !width || !height) return;
    const auto texture = rex::x360::LeerTexturaSwap(register_file_->values);
    const auto format = gpu::xenos::TextureFormat(texture.dword[1] & 0x3F);
    UpdateDisplayGamma(format);
    const bool presented = renderer_->Presentar(graphics_system_->presenter(), texture, width, height);
    if (!first_swap_) {
      first_swap_ = true;
      REXLOG_INFO("T3DOTM: first Vulkan T3DOTM swap, front buffer 0x{:08X}, {}x{}, presented={}",
                  frontbuffer_ptr, width, height, presented);
    }
    ++frames_;
  }

  bool IssueCopy() override {
    if (!renderer_) return false;
    const auto registers = rex::x360::LeerRegistrosCopia(register_file_->values);
    const bool did_copy = renderer_->Copiar(registers);
    if (!first_copy_) {
      first_copy_ = true;
      REXLOG_INFO("T3DOTM: first Vulkan T3DOTM clear or resolve, processed={}", did_copy);
    }
    return did_copy;
  }

  bool IssueDraw(gpu::xenos::PrimitiveType primitive, uint32_t index_count,
                 IndexBufferInfo*, bool) override {
    if (rex::x360::EsCopia(register_file_->values)) return IssueCopy();
    const auto mode = register_file_->Get<gpu::reg::RB_MODECONTROL>().edram_mode;
    const bool color_draw = mode == gpu::xenos::EdramMode::kColorDepth;
    if (!renderer_ || (!color_draw && mode != gpu::xenos::EdramMode::kDepthOnly)) return true;
    if (!vertex_ || (color_draw && !pixel_)) {
      if ((!vertex_ && vertex_key_) || (color_draw && !pixel_ && pixel_key_)) {
        ++missing_shader_draws_;
      }
      return true;
    }
    const uint64_t generation = ++draw_generation_;
    const rex::x360::PeticionDibujo draw{
        .registros = register_file_->values,
        .vs = vertex_,
        .ps = pixel_,
        .vs_microcodigo = vertex_->microcodigo,
        .generacion_vs = vertex_->numero,
        .generacion_constantes_vs = generation,
        .generacion_constantes_ps = generation,
        .generacion_fetch = generation,
        .generacion_encuadre = generation,
    };
    const bool drawn = renderer_->Dibujar(draw);
    if (drawn) {
      if (!first_draw_) {
        first_draw_ = true;
        REXLOG_INFO("T3DOTM: Vulkan T3DOTM accepted a shader draw (VS {:016x}, PS {:016x})",
                    vertex_->huella, pixel_ ? pixel_->huella : uint64_t(0));
      }
    } else if (!first_rejected_draw_) {
      first_rejected_draw_ = true;
      REXLOG_WARN("T3DOTM: Vulkan T3DOTM rejected a shader draw (VS {:016x}, PS {:016x})",
                  vertex_->huella, pixel_ ? pixel_->huella : uint64_t(0));
    }
    return true;
  }

  gpu::Shader* LoadShader(gpu::xenos::ShaderType type, uint32_t, const uint32_t* code,
                          uint32_t dwords) override {
    const bool pixel = type == gpu::xenos::ShaderType::kPixel;
    auto*& active = pixel ? pixel_ : vertex_;
    auto& active_key = pixel ? pixel_key_ : vertex_key_;
    active = nullptr;
    active_key = 0;
    if (!dwords || dwords > 0xFFFF || !renderer_) return nullptr;
    const uint64_t key = XXH3_64bits(code, size_t(dwords) * sizeof(*code));
    active_key = key;
    if (const auto* shader = renderer_->shader_pack()->Find(pixel, key)) {
      active = &shader->entry;
    }
    return nullptr;
  }

  std::unique_ptr<t3dotm::vk::VulkanT3dotmRenderer> renderer_;
  const rex::x360::EntradaShader* vertex_ = nullptr;
  const rex::x360::EntradaShader* pixel_ = nullptr;
  uint64_t draw_generation_ = 0;
  uint64_t vertex_key_ = 0;
  uint64_t pixel_key_ = 0;
  uint64_t frames_ = 0;
  uint64_t missing_shader_draws_ = 0;
  bool display_gamma_dirty_ = false;
  bool display_gamma_active_ = false;
  bool first_swap_ = false;
  bool first_copy_ = false;
  bool first_draw_ = false;
  bool first_rejected_draw_ = false;
};

class VulkanT3dotmGraphicsSystem final : public gpu::GraphicsSystem {
 public:
  std::string name() const override { return "T3DOTM Vulkan T3DOTM"; }

 private:
  void CreateProvider(bool with_presentation) override {
    provider_ = rex::ui::vulkan::VulkanProvider::Create(true, with_presentation);
  }
  std::unique_ptr<gpu::CommandProcessor> CreateCommandProcessor() override {
    return std::make_unique<VulkanT3dotmCommandProcessor>(this);
  }
};

}  // namespace

namespace t3dotm::vk {

std::unique_ptr<rex::system::IGraphicsSystem> CreateVulkanT3dotmGraphicsSystem() {
  return std::make_unique<VulkanT3dotmGraphicsSystem>();
}

}  // namespace t3dotm::vk
