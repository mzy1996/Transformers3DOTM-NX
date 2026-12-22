#include "../generated/t3dotm_init.h"

#include "graphics.h"
#include "trainer_menu.h"

#include <imgui.h>

#include <atomic>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>
#include <new>
#include <vector>

extern "C" {
#include <libavutil/lzo.h>
}

#include <rex/filesystem.h>
#include <rex/graphics/flags.h>
#include <rex/input/input_system.h>
#include <rex/input/switch/switch_input_driver.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/rex_app.h>
#include <rex/runtime.h>
#include <rex/ui/keybinds.h>

#if defined(T3DOTM_VULKAN_GRAPHICS)
#include <rex/ui/vulkan/provider.h>
#if defined(T3DOTM_VULKAN_BACKEND)
#include "t3dotm_vk_graphics_system.h"
#endif
#include "t3dotm_vk_descriptor_selftest.h"
#include "t3dotm_vk_final_draw_test.h"
#include "t3dotm_vk_clear_probe.h"
#include "t3dotm_vk_selftest.h"
#endif

#if defined(__SWITCH__)
#include <switch.h>
#include <rex/ui/switch_imgui_input.h>
#endif

extern "C" void t3dotm_log_free_memory(void);

namespace {

void TraceFirstCall(std::atomic_flag& seen, const char* entry, uint32_t caller) {
  if (!seen.test_and_set(std::memory_order_relaxed)) {
    REXLOG_INFO("T3DOTM: first {} call from guest return address 0x{:08X}", entry, caller);
  }
}

class T3dotmSwitchApp final : public rex::ReXApp {
 public:
  explicit T3dotmSwitchApp(rex::ui::WindowedAppContext& context)
      : ReXApp(context, "t3dotm", PPCImageConfig) {}

  static std::unique_ptr<rex::ui::WindowedApp> Create(rex::ui::WindowedAppContext& context) {
    return std::make_unique<T3dotmSwitchApp>(context);
  }

 private:
  void OnConfigurePaths(rex::PathConfig& paths) override {
    const auto folder = rex::filesystem::GetExecutableFolder();
    if (paths.game_data_root.empty()) {
      paths.game_data_root = folder / "game";
    }
    // La carpeta "update" (al lado del NRO) lleva los DOS lados del titulo de actualizacion: el parche del
    // ejecutable (default.xexp) y sus DATOS (p. ej. TransGame/Movies). El SDK la monta como update:, asi que
    // el juego puede pedir update:\TransGame\... y encontrarlo. El default.xex original no se toca.
    if (paths.update_data_root.empty() && std::filesystem::is_directory(folder / "update")) {
      paths.update_data_root = folder / "update";
      std::error_code ec;
      size_t files = 0;
      uintmax_t bytes = 0;
      for (auto it = std::filesystem::recursive_directory_iterator(paths.update_data_root, ec);
           !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        ++files;
        bytes += it->file_size(ec);
      }
      REXLOG_INFO("T3DOTM: datos del TU montados como update: {} ({} archivos, {} MB)", paths.update_data_root.string(),
                  files, bytes / (1024 * 1024));
    }
    // Los ajustes del port viven en T3DOTM.toml, al lado del NRO (como en el proyecto anterior).
    if (paths.config_path.empty()) {
      paths.config_path = folder / "T3DOTM.toml";
      std::error_code ec;
      if (!std::filesystem::is_regular_file(paths.config_path, ec)) {
        std::ofstream out(paths.config_path, std::ios::binary);
        if (out) {
          out << "# Transformers: Dark of the Moon (Switch) - ajustes del port\n"
                 "# Se crea solo la primera vez; las claves son las del SDK (cvars).\n"
                 "[gpu]\n"
                 "guest_window_mb = 4608   # ventana de memoria del invitado (los views llegan a 0xFFD00000)\n"
                 "[memory]\n"
                 "rexcrt_heap_size_mb = 256\n";
          REXLOG_INFO("T3DOTM: creado {}", paths.config_path.string());
        }
      }
    }
  }

  void OnPostInitLogging() override {
    t3dotm_log_free_memory();
    REXLOG_INFO("T3DOTM Switch build, intento {}", T3DOTM_BUILD_ATTEMPT);
  }

#if defined(T3DOTM_VULKAN_GRAPHICS)
#if defined(T3DOTM_VULKAN_PROBES)
  // P1 of the VulkanT3dotm rewrite: exercise our own descriptor/pipeline layout and command recording
  // on the live NVK device (64x64 triangle, center-pixel readback). The result is appended to the
  // normal log; the old command processor is not used by this test.
  void OnPostSetup() override {
    auto* graphics_system = runtime() ? runtime()->graphics_system() : nullptr;
    if (!graphics_system || !graphics_system->provider()) {
      REXLOG_ERROR("T3DOTM VulkanT3dotm probes FAIL: no graphics provider after SetupGuestGpu");
      return;
    }
    auto* provider =
        static_cast<rex::ui::vulkan::VulkanProvider*>(graphics_system->provider());
    auto* device = provider->vulkan_device();
    const auto pack_path = rex::filesystem::GetExecutableFolder() / "t3dotm-shaders.bin";
    auto log_result = [](const char* name, bool passed, const std::string& text) {
      if (passed) {
        REXLOG_INFO("T3DOTM VulkanT3dotm {} PASS: {}", name, text);
      } else {
        REXLOG_ERROR("T3DOTM VulkanT3dotm {} FAIL: {}", name, text);
      }
    };
    // A probe can fail at vkQueueSubmit/WaitForFences silently if NVK only reports its channel loss
    // on the next submit. Submit an empty command buffer after each probe to attribute the loss.
    auto check_queue = [&](const char* after) {
      std::string queue_report;
      const bool queue_ok = t3dotm::vk::CheckVulkanQueueAlive(device, queue_report);
      if (queue_ok) {
        REXLOG_INFO("T3DOTM VulkanT3dotm queue-check after {}: OK", after);
      } else {
        REXLOG_ERROR("T3DOTM VulkanT3dotm queue-check after {} FAILED: {}", after, queue_report);
      }
      return queue_ok;
    };
    std::string report;
    bool ok = t3dotm::vk::RunVulkanSmokeTest(device, report);
    log_result("P1 selftest", ok, report);
    check_queue("P1 selftest");
    ok = t3dotm::vk::RunT3dotmShaderPackProbe(device, pack_path, report);
    log_result("shader-pack probe", ok, report);
    check_queue("shader-pack probe");
    ok = t3dotm::vk::RunT3dotmPipelineProbe(device, pack_path, report);
    log_result("pipeline probe", ok, report);
    check_queue("pipeline probe");
    ok = t3dotm::vk::RunVulkanDescriptorBindingTest(device, report);
    log_result("descriptor test", ok, report);
    check_queue("descriptor test");
    ok = t3dotm::vk::RunT3dotmFinalDrawTest(device, pack_path, report);
    log_result("final-draw test", ok, report);
    check_queue("final-draw test");
    ok = t3dotm::vk::RunVulkanT3dotmClearProbe(device, report);
    log_result("T3DOTM clear/readback probe", ok, report);
    check_queue("T3DOTM clear/readback probe");
  }
#endif  // T3DOTM_VULKAN_PROBES
#endif

  // La fuente GameHanFont-16px-hei.ttf se registra en el atlas de ImGui antes
  // de que este se construya. Solo la usa el dialogo del trainer; los demas
  // overlays del SDK conservan la fuente por defecto.
  void OnConfigureFonts(ImFontAtlas* atlas) override {
    T3dotmConfigureTrainerFonts(atlas);
  }

  // El trainer (Trainer.xex TU1) vive en su propio dialogo ImGui. El driver de
  // mando de Switch traduce L+R+L3+R3 en la tecla F8; aqui se abre o se cierra.
  void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {
    rex::ui::RegisterBind("bind_t3dotm_trainer", "F8", "Toggle T3DOTM trainer menu",
                          [this, drawer] {
                            if (trainer_menu_) {
                              trainer_menu_.reset();
                            } else {
                              trainer_menu_ = T3dotmCreateTrainerDialog(drawer);
                            }
                          });
  }

  void OnShutdown() override {
    rex::ui::UnregisterBind("bind_t3dotm_trainer");
    trainer_menu_.reset();
  }

  void OnPreSetup(rex::RuntimeConfig& config) override {
#if defined(T3DOTM_VULKAN_GRAPHICS)
    // v98: the deko3d branch replaced graphics with its own system; the Vulkan branch must explicitly select
    // the SDK's xenos GPU plugin, otherwise ReXApp leaves the GPU backend unset (Vd* calls are ignored, black).
    // v103 Vulkan-only low-cost test knobs (deko3d path unchanged): the heavy 942-draw menu is GPU-bound on NVK.
    //   - anisotropic_override default 3 forces 8x anisotropic for every eligible texture; -1 keeps the title's own.
    //   - gamma_render_target_as_unorm16 default true uses wider RGBA16 render targets; false uses sRGB formats.
    //   - occlusion_query_enable false falls back to the SDK's constant sample-count path (no per-draw Vulkan
    //     queries / query-readback sync) — valid Xenia fallback when host occlusion queries cost too much.
    REXCVAR_SET(anisotropic_override, -1);
    REXCVAR_SET(gamma_render_target_as_unorm16, false);
    REXCVAR_SET(occlusion_query_enable, false);
#if defined(T3DOTM_VULKAN_BACKEND)
    // Runtime-enable switch for the Vulkan T3DOTM rewrite. Until its draw/copy/present are
    // implemented this flag is OFF in the normal build; when ON, do not create the old Xenos
    // plug-in VulkanCommandProcessor at all.
    config.gpu_plugin.clear();
    config.graphics = t3dotm::vk::CreateVulkanT3dotmGraphicsSystem();
#else
    config.gpu_plugin = "xenos";
#endif
#else
    config.gpu_plugin.clear();
    config.graphics = CreateSwitchGraphicsSystem();
#endif
    // The native pad driver polls libnx directly. The desktop mouse and
    // keyboard driver can keep a stale window reference during SDK shutdown.
    config.input_factory = [](bool) -> std::unique_ptr<rex::system::IInputSystem> {
      auto input = std::make_unique<rex::input::InputSystem>(nullptr);
      auto pad = std::make_unique<rex::input::nx::SwitchInputDriver>(nullptr, 0);
      if (XSUCCEEDED(pad->Setup())) {
        input->AddDriver(std::move(pad));
      }
      input->SetDeviceAssignment(std::make_unique<rex::input::SlotAssignment>());
      return input;
    };
  }

  bool ConstructRuntime(const rex::PathConfig& paths) override {
    std::error_code error;
    if (!std::filesystem::is_regular_file(paths.game_data_root / "TransGame" / "Xbox360TOC.txt",
                                          error)) {
      REXLOG_ERROR("T3DOTM: missing TransGame/Xbox360TOC.txt under {}", paths.game_data_root.string());
      return false;
    }
    if (!ReXApp::ConstructRuntime(paths)) {
      return false;
    }
    // El callback activo que instala ReXApp solo mira sus overlays conocidos: con
    // el menu del trainer como unico dialogo abierto seguiria diciendo que el
    // mando es para el juego. Se sustituye por el mismo criterio basado en
    // JuegoRecibeMando, pero condicionado a que exista cualquier dialogo ImGui
    // (HasDialogs), que es lo que dibuja ImGuiDrawer y lo que activa NavActive.
    if (auto* input = static_cast<rex::input::InputSystem*>(runtime()->input_system())) {
      input->SetActiveCallback([this] {
        rex::ui::ImGuiDrawer* drawer = imgui_drawer();
        if (!drawer || !drawer->HasDialogs()) {
          return true;
        }
#if defined(__SWITCH__)
        return rex::ui::nx::JuegoRecibeMando(drawer->GetIO());
#else
        return !drawer->GetIO().WantCaptureMouse;
#endif
      });
    }
    REXLOG_INFO("T3DOTM: loaded default.xex from {}", paths.game_data_root.string());
    return true;
  }

  void OnPostLaunchModule(rex::system::XThread*) override {
    REXLOG_INFO("T3DOTM: resuming initial guest thread");
  }

  std::unique_ptr<rex::ui::ImGuiDialog> trainer_menu_;
};

}  // namespace

// Entry points verified for the retail XEX with SHA-256 107314b11111cef557b9bcee243b0a865c964f59cde99030c152265033934b22.
// The strong definitions trace the generated functions and forward all guest state unchanged.
// t3dotm-wfc: los ganchos de entrada del port de referencia (xstart 0x826FB0B8, creacion del dispositivo
// 0x82480360, Swap 0x8248E850, lector de paquetes 0x82B1CC80 y decodificador LZO 0x835846E0) son direcciones de
// War for Cybertron; en este XEX no existen. Se dejan fuera hasta identificar las nuestras.

REX_DEFINE_APP(t3dotm, T3dotmSwitchApp::Create)
