#include "t3dotm_vk_renderer.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include <rex/ui/vulkan/device.h>
#include <rex/x360/peticion.h>

#include "t3dotm_vk_commands.h"
#include "t3dotm_vk_descriptor_layout.h"
#include "t3dotm_vk_render_targets.h"
#include "t3dotm_vk_resolved_textures.h"
#include "t3dotm_vk_shader_modules.h"
#include "t3dotm_vk_pipeline.h"
#include "t3dotm_vk_descriptor_pool.h"
#include "t3dotm_vk_rectangle.h"
#include "t3dotm_vk_texture_cache.h"
#include "t3dotm_vk_resolve_copy.h"
#include "t3dotm_shader_pack.h"

namespace t3dotm::vk {

VulkanT3dotmRenderer::VulkanT3dotmRenderer(const rex::ui::vulkan::VulkanDevice* device,
                                     rex::memory::Memory* memory)
    : device_(device), memory_(memory) {}

VulkanT3dotmRenderer::~VulkanT3dotmRenderer() {
  T3dotmVkReleaseFrameDrawResources();
  if (descriptor_pool_) descriptor_pool_->Shutdown();
  descriptor_pool_.reset();
  if (pipelines_) pipelines_->Shutdown();
  pipelines_.reset();
  if (rectangles_) rectangles_->Shutdown();
  rectangles_.reset();
  if (textures_) textures_->Shutdown();
  textures_.reset();
  if (resolve_copy_) resolve_copy_->Shutdown();
  resolve_copy_.reset();
  if (shader_modules_) shader_modules_->Shutdown();
  shader_modules_.reset();
  if (commands_) commands_->Shutdown();
  commands_.reset();
  if (targets_) targets_->Shutdown();
  targets_.reset();
  if (resolved_) resolved_->Shutdown();
  resolved_.reset();
  if (layouts_ && device_) layouts_->Destroy(device_);
}

bool VulkanT3dotmRenderer::Initialize(const std::filesystem::path& shader_pack_path,
                                   std::string& error) {
  if (initialized_) return true;
  if (!device_ || device_->device() == VK_NULL_HANDLE) {
    error = "VulkanT3dotmRenderer: null Vulkan device";
    return false;
  }
  if (!device_->functions().vkCmdBeginRendering || !device_->functions().vkCmdEndRendering ||
      !device_->functions().vkCmdClearAttachments) {
    error = "VulkanT3dotmRenderer: VK_KHR_dynamic_rendering is not enabled in this VulkanDevice";
    return false;
  }
  shaders_ = std::make_unique<ShaderPack>();
  if (!LoadShaderPack(shader_pack_path, *shaders_, error)) {
    shaders_.reset();
    return false;
  }
  layouts_ = std::make_unique<T3dotmVkDescriptorLayouts>();
  if (!layouts_->Create(device_, error)) {
    layouts_.reset();
    shaders_.reset();
    return false;
  }
  targets_ = std::make_unique<T3dotmVkTargetCache>();
  if (!targets_->Initialize(device_, error)) {
    targets_.reset();
    layouts_->Destroy(device_);
    layouts_.reset();
    shaders_.reset();
    return false;
  }
  commands_ = std::make_unique<T3dotmVkCommandRecorder>();
  if (!commands_->Initialize(device_, error)) {
    commands_.reset();
    targets_->Shutdown();
    targets_.reset();
    layouts_->Destroy(device_);
    layouts_.reset();
    shaders_.reset();
    return false;
  }
  commands_->SetBatchMode(true);  // one command buffer per frame; Flush() in Presentar
  resolved_ = std::make_unique<T3dotmVkResolvedCache>();
  if (!resolved_->Initialize(device_, error)) {
    resolved_.reset();
    commands_->Shutdown();
    commands_.reset();
    targets_->Shutdown();
    targets_.reset();
    layouts_->Destroy(device_);
    layouts_.reset();
    shaders_.reset();
    return false;
  }
  shader_modules_ = std::make_unique<T3dotmVkShaderModuleCache>();
  if (!shader_modules_->Initialize(device_)) {
    shader_modules_.reset();
    resolved_->Shutdown();
    resolved_.reset();
    commands_->Shutdown();
    commands_.reset();
    targets_->Shutdown();
    targets_.reset();
    layouts_->Destroy(device_);
    layouts_.reset();
    shaders_.reset();
    return false;
  }
  pipelines_ = std::make_unique<T3dotmVkPipelineCache>();
  if (!pipelines_->Initialize(device_, layouts_.get(), shader_modules_.get())) {
    pipelines_.reset();
    shader_modules_->Shutdown();
    shader_modules_.reset();
    resolved_->Shutdown();
    resolved_.reset();
    commands_->Shutdown();
    commands_.reset();
    targets_->Shutdown();
    targets_.reset();
    layouts_->Destroy(device_);
    layouts_.reset();
    shaders_.reset();
    return false;
  }
  descriptor_pool_ = std::make_unique<T3dotmVkDescriptorPool>();
  // A bounded 64-draw batch uses at most 320 sets. 1024 leaves ample headroom and avoids the
  // memory pressure of v128's 6000-set pool (which overwhelmed the very tight Switch process
  // memory and was followed by an MMU fault after the first menu transition).
  if (!descriptor_pool_->Initialize(device_, 1024, error)) {
    descriptor_pool_.reset();
    pipelines_->Shutdown();
    pipelines_.reset();
    shader_modules_->Shutdown();
    shader_modules_.reset();
    resolved_->Shutdown();
    resolved_.reset();
    commands_->Shutdown();
    commands_.reset();
    targets_->Shutdown();
    targets_.reset();
    layouts_->Destroy(device_);
    layouts_.reset();
    shaders_.reset();
    return false;
  }
  rectangles_ = std::make_unique<T3dotmVkRectangleCache>();
  textures_ = std::make_unique<T3dotmVkTextureCache>();
  textures_->Initialize(device_, memory_);
  resolve_copy_ = std::make_unique<T3dotmVkResolveCopy>();
  if (!resolve_copy_->Initialize(device_, error)) {
    resolve_copy_.reset();
    return false;
  }
  initialized_ = true;
  return true;
}

void VulkanT3dotmRenderer::RampaGamma(const std::array<std::array<uint16_t, 3>, 256>&) {}

void VulkanT3dotmRenderer::EmpezarOclusion(uint32_t) {}

bool VulkanT3dotmRenderer::TerminarOclusion(uint32_t, uint64_t& muestras) {
  muestras = 0;
  return false;
}

void VulkanT3dotmRenderer::EstadisticasOclusion(uint64_t valores[5]) const {
  for (int i = 0; i < 5; ++i) valores[i] = 0;
}

rex::x360::EstadisticasDibujos VulkanT3dotmRenderer::EstadisticasDeDibujos() const {
  return {};
}

void VulkanT3dotmRenderer::Estadisticas(uint64_t& copias, uint64_t& borrados, uint64_t& presentados,
                                     uint64_t& rechazos) const {
  copias = borrados = presentados = rechazos = 0;
}

void VulkanT3dotmRenderer::TiempoGpu(uint64_t& nanosegundos, uint64_t& trabajos) const {
  nanosegundos = trabajos = 0;
}

void VulkanT3dotmRenderer::EsperasGpu(uint64_t& veces, uint64_t& nanosegundos) const {
  veces = nanosegundos = 0;
}

void VulkanT3dotmRenderer::DuracionTrabajosGpu(uint64_t& veces, uint64_t& nanosegundos) const {
  veces = nanosegundos = 0;
}

void VulkanT3dotmRenderer::CosteGrabar(uint64_t coste[6]) const {
  for (int i = 0; i < 6; ++i) coste[i] = 0;
}

void VulkanT3dotmRenderer::TiempoGpuPorCategoria(
    std::array<uint64_t, rex::x360::kGpuCategorias>& nanosegundos) const {
  nanosegundos.fill(0);
}

void VulkanT3dotmRenderer::EstadisticasPipeline(
    std::array<uint64_t, rex::x360::kGpuCategorias>& fragmentos,
    std::array<uint64_t, rex::x360::kGpuCategorias>& vertices,
    std::array<uint64_t, rex::x360::kGpuCategorias>& primitivas) const {
  fragmentos.fill(0);
  vertices.fill(0);
  primitivas.fill(0);
}

void VulkanT3dotmRenderer::CopiasPorTamano(std::array<uint64_t, 4>& copias,
                                        std::array<uint64_t, 4>& pixeles) const {
  copias.fill(0);
  pixeles.fill(0);
}

void VulkanT3dotmRenderer::EstadisticasPorShader(std::vector<uint64_t>& fragmentos,
                                              std::vector<uint64_t>& dibujos,
                                              uint64_t& fotogramas) const {
  fragmentos.clear();
  dibujos.clear();
  fotogramas = 0;
}

void VulkanT3dotmRenderer::IntervalosEntreSwaps(std::array<uint64_t, rex::x360::kCubetasSwap>& cubetas,
                                             uint64_t& solapes, double& peor_ms) const {
  cubetas.fill(0);
  solapes = 0;
  peor_ms = 0.0;
}

void VulkanT3dotmRenderer::CostePresentar(uint64_t coste[12]) const {
  for (int i = 0; i < 12; ++i) coste[i] = 0;
}

}  // namespace t3dotm::vk
