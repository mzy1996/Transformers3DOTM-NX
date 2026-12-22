// T3DOTM new Vulkan render backend (goal goal-3dbc527b).
//
// This is the replacement for the generic Xenia VulkanCommandProcessor GPU work: the same
// high-level entry points as the deko3d DestinosNativos renderer (copiar / presentar / dibujar)
// are implemented here without any deko3d API. The existing Xenos command decoding and WFC draw
// decision logic can therefore stay where it is while this class owns Vulkan resources, shaders
// and command recording.
//
// Existing pieces reused from the rewrite foundation (validated on hardware in v104-v112):
//   - ShaderPack (251 WFC SPIR-V shaders; 41 VS $Globals relocated from set0 binding0 to set2)
//   - WfcVkDescriptorLayouts (set0 textures, set1 samplers, set2 $Globals UBO, set4 dynamic UBOs)
//   - VulkanDevice/VulkanProvider/presenter from the working NVK build.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <rex/x360/destinos.h>

namespace rex::memory {
class Memory;
}
namespace rex::ui::vulkan {
class VulkanDevice;
}
namespace t3dotm::vkwfc {
class ShaderPack;
struct WfcVkDescriptorLayouts;
class WfcVkTargetCache;
class WfcVkCommandRecorder;
class WfcVkResolvedCache;
class WfcVkShaderModuleCache;
class WfcVkPipelineCache;
class WfcVkDescriptorPool;
class WfcVkRectangleCache;
class WfcVkTextureCache;
class WfcVkResolveCopy;
}  // namespace t3dotm::vkwfc

namespace t3dotm::vkwfc {

// The first phase only establishes the real renderer object and its Vulkan device/descriptor
// prerequisites. The draw / copy / present methods are intentionally not implemented yet; they
// return false until their resource path is ported. No caller enables this object by default.
class VulkanWfcRenderer final : public rex::x360::DestinosNativos {
 public:
  VulkanWfcRenderer(const rex::ui::vulkan::VulkanDevice* device, rex::memory::Memory* memory);
  ~VulkanWfcRenderer() override;

  VulkanWfcRenderer(const VulkanWfcRenderer&) = delete;
  VulkanWfcRenderer& operator=(const VulkanWfcRenderer&) = delete;

  bool Initialize(const std::filesystem::path& shader_pack_path, std::string& error);
  bool initialized() const { return initialized_; }
  const ShaderPack* shader_pack() const { return shaders_.get(); }
  const rex::ui::vulkan::VulkanDevice* device() const { return device_; }
  const WfcVkDescriptorLayouts* descriptor_layouts() const { return layouts_.get(); }
  const WfcVkTargetCache* target_cache() const { return targets_.get(); }
  WfcVkResolvedCache* resolved_cache() const { return resolved_.get(); }
  WfcVkCommandRecorder* commands() const { return commands_.get(); }
  WfcVkShaderModuleCache* shader_modules() const { return shader_modules_.get(); }
  WfcVkPipelineCache* pipelines() const { return pipelines_.get(); }
  WfcVkDescriptorPool* descriptor_pool() const { return descriptor_pool_.get(); }
  WfcVkRectangleCache* rectangles() const { return rectangles_.get(); }
  WfcVkTextureCache* textures() const { return textures_.get(); }
  WfcVkResolveCopy* resolve_copy() const { return resolve_copy_.get(); }

  // DestinosNativos -- phase 1 stubs; implemented incrementally.
  bool Copiar(const rex::x360::RegistrosCopia& registros) override;
  bool Presentar(rex::ui::Presenter* presentador, const rex::x360::TexturaSwap& swap,
                 uint32_t ancho, uint32_t alto) override;
  void RampaGamma(const std::array<std::array<uint16_t, 3>, 256>& rampa) override;
  void EmpezarOclusion(uint32_t base) override;
  bool TerminarOclusion(uint32_t base, uint64_t& muestras) override;
  void EstadisticasOclusion(uint64_t valores[5]) const override;
  bool Dibujar(const rex::x360::PeticionDibujo& peticion) override;
  rex::x360::EstadisticasDibujos EstadisticasDeDibujos() const override;
  void EsperarSubidas() override {}
  uint64_t CopiasProfundidad() const override { return 0; }
  uint64_t BorradosProfundidad() const override { return 0; }
  void Estadisticas(uint64_t& copias, uint64_t& borrados, uint64_t& presentados,
                    uint64_t& rechazos) const override;
  void TiempoGpu(uint64_t& nanosegundos, uint64_t& trabajos) const override;
  uint64_t MarcaGpuFinalNs() const override { return 0; }
  uint64_t TrabajosMarcasPrecisas() const override { return 0; }
  void EsperasGpu(uint64_t& veces, uint64_t& nanosegundos) const override;
  void DuracionTrabajosGpu(uint64_t& veces, uint64_t& nanosegundos) const override;
  void CosteGrabar(uint64_t coste[6]) const override;
  void TiempoGpuPorCategoria(std::array<uint64_t, rex::x360::kGpuCategorias>& nanosegundos) const override;
  void EstadisticasPipeline(std::array<uint64_t, rex::x360::kGpuCategorias>& fragmentos,
                            std::array<uint64_t, rex::x360::kGpuCategorias>& vertices,
                            std::array<uint64_t, rex::x360::kGpuCategorias>& primitivas) const override;
  void CopiasPorTamano(std::array<uint64_t, 4>& copias,
                       std::array<uint64_t, 4>& pixeles) const override;
  void EstadisticasPorShader(std::vector<uint64_t>& fragmentos, std::vector<uint64_t>& dibujos,
                             uint64_t& fotogramas) const override;
  void IntervalosEntreSwaps(std::array<uint64_t, rex::x360::kCubetasSwap>& cubetas,
                            uint64_t& solapes, double& peor_ms) const override;
  void CostePresentar(uint64_t coste[12]) const override;

 private:
  bool WfcRectangle(const rex::x360::RegistrosCopia& registros, uint32_t pitch, int32_t& x0,
                    int32_t& y0, int32_t& x1, int32_t& y1);

  const rex::ui::vulkan::VulkanDevice* device_ = nullptr;
  rex::memory::Memory* memory_ = nullptr;
  std::unique_ptr<ShaderPack> shaders_;
  std::unique_ptr<WfcVkDescriptorLayouts> layouts_;
  std::unique_ptr<WfcVkTargetCache> targets_;
  std::unique_ptr<WfcVkResolvedCache> resolved_;
  std::unique_ptr<WfcVkCommandRecorder> commands_;
  std::unique_ptr<WfcVkShaderModuleCache> shader_modules_;
  std::unique_ptr<WfcVkPipelineCache> pipelines_;
  std::unique_ptr<WfcVkDescriptorPool> descriptor_pool_;
  std::unique_ptr<WfcVkRectangleCache> rectangles_;
  std::unique_ptr<WfcVkTextureCache> textures_;
  std::unique_ptr<WfcVkResolveCopy> resolve_copy_;
  // v144: deko RenderDk v95 "missing 1E1g3 scene resolve" workaround state. See
  // dibujos.cpp:1703: after a 1E1g12 resolve, the guest sometimes does not resolve 1E1g3
  // (the exact 3C2 scene copy) into the same 1040x592 temp before 3D5f2, so 3D5f2 samples
  // the bright 1E1g12 content instead of the scene and produces a white wedge/absent menu
  // background. We record the last 1E1g12 destination and frame; Dibujar injects the missing
  // 1E1g3 copy right before a 3D5f2 (format 2) draw in the same frame.
  uint64_t frame_index_ = 0;
  // v192: non-owner passes must not overwrite the shared base000 scene depth attachment.
  uint32_t escena_1e1g12_base_ = 0;
  uint64_t escena_1e1g12_frame_ = 0;
  bool falta_resuelta_escena_ = false;
  uint64_t escena_resuelta_inyectada_ = 0;
  // v146 diagnostics: does Dibujar ever receive/record the scene target 3C2g3?
  uint64_t debug_3c2_entries_ = 0;
  uint64_t debug_3c2_recorded_ = 0;
  uint64_t debug_3c2_1040_entries_ = 0;
  uint64_t debug_3c2_1040_recorded_ = 0;
  uint64_t debug_3c2_1040_color_entries_ = 0;
  uint64_t debug_3c2_1040_color_recorded_ = 0;
  uint64_t debug_quad_entries_ = 0;
  uint64_t debug_quad_recorded_ = 0;
  bool initialized_ = false;
};

// Frees the per-draw VkBuffers/images/samplers retained for the frame command buffer. Must only be
// called after that buffer has been submitted and waited (Presentar flushes first).
void WfcVkReleaseFrameDrawResources();

}  // namespace t3dotm::vkwfc
