#include "../generated/t3dotm_init.h"

#include "graphics.h"
#include "trainer_menu.h"

#include <imgui.h>

#include <atomic>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <limits>
#include <mutex>
#include <new>
#include <thread>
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
extern "C" unsigned RexSwitchProcessCoreMask(void);
extern "C" void RexSetGuestThreadCoresAtStart(int main_core, uint32_t others_mask, int others_preferred);
extern "C" bool RexSwitchSetCustomGuestThreadPlacement(int preferred_core, uint32_t core_mask, int priority);
#endif

REXCVAR_DEFINE_BOOL(t3dotm_auto_clocks, true, "Switch/Clocks",
                    "Automatically lock Switch CPU/GPU/EMC clocks in both handheld and docked modes "
                    "(1785 MHz CPU / 921.6 MHz GPU / 1600 MHz RAM)");
REXCVAR_DEFINE_INT32(t3dotm_handheld_cpu_mhz, 1785, "Switch/Clocks",
                     "Target CPU clock in MHz in handheld mode (1785 MHz)");
REXCVAR_DEFINE_INT32(t3dotm_handheld_gpu_mhz, 921, "Switch/Clocks",
                     "Target GPU clock in MHz in handheld mode (921 = 921.6 MHz max Tegra X1 GPCPLL)");
REXCVAR_DEFINE_INT32(t3dotm_handheld_mem_mhz, 1600, "Switch/Clocks",
                     "Target EMC memory clock in MHz in handheld mode (1600 = full memory bandwidth)");
REXCVAR_DEFINE_INT32(t3dotm_docked_cpu_mhz, 1785, "Switch/Clocks",
                     "Target CPU clock in MHz in docked mode (1785 MHz)");
REXCVAR_DEFINE_INT32(t3dotm_docked_gpu_mhz, 921, "Switch/Clocks",
                     "Target GPU clock in MHz in docked mode (921 = 921.6 MHz max Tegra X1 GPCPLL)");
REXCVAR_DEFINE_INT32(t3dotm_docked_mem_mhz, 1600, "Switch/Clocks",
                     "Target EMC memory clock in MHz in docked mode (1600 MHz)");

extern "C" void t3dotm_log_free_memory(void);

namespace {

#if defined(__SWITCH__)
class SwitchAutoClockGuard {
 public:
  ~SwitchAutoClockGuard() { Stop(); }

  void Start() {
    if (running_ || !REXCVAR_GET(t3dotm_auto_clocks)) {
      return;
    }
    use_clkrst_ = hosversionAtLeast(8, 0, 0);
    if (use_clkrst_) {
      if (R_FAILED(clkrstInitialize())) {
        REXLOG_WARN("T3DOTM clocks: clkrstInitialize failed; automatic clock control unavailable");
        return;
      }
      const bool ok_cpu = R_SUCCEEDED(clkrstOpenSession(&ses_cpu_, PcvModuleId_CpuBus, 3));
      const bool ok_gpu = R_SUCCEEDED(clkrstOpenSession(&ses_gpu_, PcvModuleId_GPU, 3));
      const bool ok_emc = R_SUCCEEDED(clkrstOpenSession(&ses_emc_, PcvModuleId_EMC, 3));
      if (!ok_cpu || !ok_gpu || !ok_emc) {
        REXLOG_WARN("T3DOTM clocks: clkrstOpenSession failed (cpu={} gpu={} emc={})", ok_cpu, ok_gpu, ok_emc);
        if (ok_cpu) clkrstCloseSession(&ses_cpu_);
        if (ok_gpu) clkrstCloseSession(&ses_gpu_);
        if (ok_emc) clkrstCloseSession(&ses_emc_);
        clkrstExit();
        return;
      }
      sessions_open_ = true;
    } else {
      if (R_FAILED(pcvInitialize())) {
        REXLOG_WARN("T3DOTM clocks: pcvInitialize failed; automatic clock control unavailable");
        return;
      }
      sessions_open_ = true;
    }

    orig_cpu_ = GetHz(0);
    orig_gpu_ = GetHz(1);
    orig_emc_ = GetHz(2);
    REXLOG_INFO("T3DOTM clocks: initial hardware clocks CPU {:.1f} MHz, GPU {:.1f} MHz, MEM {:.1f} MHz (via {})",
                orig_cpu_ / 1e6, orig_gpu_ / 1e6, orig_emc_ / 1e6, use_clkrst_ ? "clkrst" : "pcv");

    ApplyOnce(true);
    stop_ = false;
    running_ = true;
    worker_ = std::thread([this] { Loop(); });
  }

  void Stop() {
    if (running_) {
      {
        std::lock_guard<std::mutex> lock(mu_);
        stop_ = true;
      }
      cv_.notify_all();
      if (worker_.joinable()) {
        worker_.join();
      }
      running_ = false;
    }
    if (sessions_open_) {
      if (orig_cpu_) SetHz(0, orig_cpu_);
      if (orig_gpu_) SetHz(1, orig_gpu_);
      if (orig_emc_) SetHz(2, orig_emc_);
      if (use_clkrst_) {
        clkrstCloseSession(&ses_cpu_);
        clkrstCloseSession(&ses_gpu_);
        clkrstCloseSession(&ses_emc_);
        clkrstExit();
      } else {
        pcvExit();
      }
      sessions_open_ = false;
    }
  }

 private:
  static u32 ExactCpuHz(int mhz) {
    if (mhz <= 0) return 0;
    switch (mhz) {
      case 1020: return 1020000000u;
      case 1122: return 1122000000u;
      case 1224: return 1224000000u;
      case 1326: return 1326000000u;
      case 1428: return 1428000000u;
      case 1581: return 1581000000u;
      case 1683: return 1683000000u;
      case 1785: return 1785000000u;
      default:   return static_cast<u32>(mhz) * 1000000u;
    }
  }

  static u32 ExactGpuHz(int mhz) {
    if (mhz <= 0) return 0;
    switch (mhz) {
      case 307:            return 307200000u;
      case 384:            return 384000000u;
      case 460: case 461:  return 460800000u;
      case 537: case 538:  return 537600000u;
      case 614:            return 614400000u;
      case 691:            return 691200000u;
      case 768:            return 768000000u;
      case 844: case 845:  return 844800000u;
      case 921: case 922:  return 921600000u;
      default:             return static_cast<u32>(mhz) * 1000000u;
    }
  }

  static u32 ExactMemHz(int mhz) {
    if (mhz <= 0) return 0;
    switch (mhz) {
      case 1331: return 1331200000u;
      case 1600: return 1600000000u;
      default:   return static_cast<u32>(mhz) * 1000000u;
    }
  }

  u32 GetHz(int which) {
    u32 hz = 0;
    if (use_clkrst_) {
      ClkrstSession* s = which == 0 ? &ses_cpu_ : (which == 1 ? &ses_gpu_ : &ses_emc_);
      clkrstGetClockRate(s, &hz);
    } else {
      PcvModule m = which == 0 ? PcvModule_CpuBus : (which == 1 ? PcvModule_GPU : PcvModule_EMC);
      pcvGetClockRate(m, &hz);
    }
    return hz;
  }

  bool SetHz(int which, u32 hz) {
    if (!hz) return false;
    if (use_clkrst_) {
      ClkrstSession* s = which == 0 ? &ses_cpu_ : (which == 1 ? &ses_gpu_ : &ses_emc_);
      return R_SUCCEEDED(clkrstSetClockRate(s, hz));
    } else {
      PcvModule m = which == 0 ? PcvModule_CpuBus : (which == 1 ? PcvModule_GPU : PcvModule_EMC);
      return R_SUCCEEDED(pcvSetClockRate(m, hz));
    }
  }

  static bool NeedsUpdate(u32 current, u32 target) {
    if (!target) return false;
    // 1600.0 MHz EMC PLL reads back as 1597.5 MHz on hardware; 15 MHz margin avoids redundant PLL writes.
    constexpr u32 kMarginHz = 15000000u;
    return current > target ? (current - target > kMarginHz) : (target - current > kMarginHz);
  }

  void ApplyOnce(bool force_log) {
    const AppletOperationMode op_mode = appletGetOperationMode();
    const bool docked = (op_mode == AppletOperationMode_Console);
    const int mode_id = docked ? 1 : 0;
    const bool mode_changed = (mode_id != last_mode_);

    const u32 target_cpu = ExactCpuHz(docked ? REXCVAR_GET(t3dotm_docked_cpu_mhz)
                                             : REXCVAR_GET(t3dotm_handheld_cpu_mhz));
    const u32 target_gpu = ExactGpuHz(docked ? REXCVAR_GET(t3dotm_docked_gpu_mhz)
                                             : REXCVAR_GET(t3dotm_handheld_gpu_mhz));
    const u32 target_emc = ExactMemHz(docked ? REXCVAR_GET(t3dotm_docked_mem_mhz)
                                             : REXCVAR_GET(t3dotm_handheld_mem_mhz));

    u32 cur_cpu = GetHz(0);
    u32 cur_gpu = GetHz(1);
    u32 cur_emc = GetHz(2);
    // Emulator guard (Ryujinx returns 0 Hz for all clkrst reads).
    if (cur_cpu == 0 && cur_gpu == 0 && cur_emc == 0) {
      return;
    }

    bool touched = false;
    if (mode_changed || NeedsUpdate(cur_cpu, target_cpu)) {
      SetHz(0, target_cpu);
      touched = true;
    }
    if (mode_changed || NeedsUpdate(cur_gpu, target_gpu)) {
      SetHz(1, target_gpu);
      touched = true;
    }
    if (mode_changed || NeedsUpdate(cur_emc, target_emc)) {
      SetHz(2, target_emc);
      touched = true;
    }

    if (force_log || mode_changed || (touched && reapply_logs_ < 8)) {
      if (touched && !force_log && !mode_changed) {
        ++reapply_logs_;
      }
      last_mode_ = mode_id;
      cur_cpu = GetHz(0);
      cur_gpu = GetHz(1);
      cur_emc = GetHz(2);
      REXLOG_INFO("T3DOTM clocks [{}]: target CPU {:.1f} / GPU {:.1f} / MEM {:.1f} MHz -> actual CPU {:.1f} / "
                  "GPU {:.1f} / MEM {:.1f} MHz",
                  docked ? "docked" : "handheld", target_cpu / 1e6, target_gpu / 1e6, target_emc / 1e6,
                  cur_cpu / 1e6, cur_gpu / 1e6, cur_emc / 1e6);
    }
  }

  void Loop() {
    // Clear libnx's 27 user TLS slots on this thread so SaltySD/newlib eh_globals_dtor never dereferences stale bytes on exit.
    std::memset(static_cast<char*>(armGetTls()) + 0x108, 0, 27 * sizeof(void*));
    std::unique_lock<std::mutex> lock(mu_);
    while (!stop_) {
      cv_.wait_for(lock, std::chrono::milliseconds(250), [this] { return stop_; });
      if (stop_) break;
      lock.unlock();
      ApplyOnce(false);
      lock.lock();
    }
  }

  ClkrstSession ses_cpu_{};
  ClkrstSession ses_gpu_{};
  ClkrstSession ses_emc_{};
  u32 orig_cpu_ = 0, orig_gpu_ = 0, orig_emc_ = 0;
  int last_mode_ = -1;
  uint32_t reapply_logs_ = 0;
  bool use_clkrst_ = true;
  bool sessions_open_ = false;
  bool running_ = false;
  bool stop_ = false;
  std::mutex mu_;
  std::condition_variable cv_;
  std::thread worker_;
};
#endif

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
    REXLOG_INFO("T3DOTM Switch v1.0.1 (build {})", T3DOTM_BUILD_ATTEMPT);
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
#if defined(__SWITCH__)
    clock_guard_.Stop();
#endif
  }

  void OnPreSetup(rex::RuntimeConfig& config) override {
#if defined(__SWITCH__)
    // Start persistent clkrst/pcv dual-mode automatic clock controller:
    //   Handheld & Docked -> Max performance clocks (CPU 1785 MHz, GPU 921.6 MHz, EMC 1600 MHz)
    clock_guard_.Start();

    // 4-core UE3 layout (with automatic 3-core fallback):
    //   Core 0: UE3 Main GameThread exclusively (UI thread moved off Core 0 via asura_switch_ui_thread_off_core0)
    //   Core 1: Deko3D GPU Commands / PM4 ring thread
    //   Core 2: UE3 RenderingThread & physics workers (HW1/HW2)
    //   Core 3: Bink FMV decoder, async LZO package streaming (HW3-HW5), XMA audio & background shader compiler
    const unsigned proc_cores = RexSwitchProcessCoreMask();
    const uint32_t worker_mask = (proc_cores & 0x8u) ? 0xEu : 0x6u;
    const int worker_pref = (proc_cores & 0x4u) ? 2 : 1;
    RexSetGuestThreadCoresAtStart(0, worker_mask, worker_pref);
    REXLOG_INFO("T3DOTM: Switch core layout configured (process_cores=0x{:X}, main=0, workers=0x{:X}@{})",
                proc_cores, worker_mask, worker_pref);
#endif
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
        return rex::ui::nx::GameReceivesGamepad(drawer->GetIO());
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
#if defined(__SWITCH__)
  SwitchAutoClockGuard clock_guard_;
#endif
};

}  // namespace

#if defined(__SWITCH__)
// Direct UE3 hardware-thread >= 3 workers (Bink video decoding, async .xxx LZO streaming, audio jobs) to prefer Core 3
// (mask 0xC = Cores 2-3) whenever all 4 Switch cores are granted, keeping Core 0 (Game) and Core 1 (GPU Ring) clear.
extern "C" void RexAppGuestThreadStarting(uint32_t entry, uint32_t, uint8_t*, const char* name, uint32_t game_cpu) {
  const unsigned proc_cores = RexSwitchProcessCoreMask();
  if ((proc_cores & 0x8u) != 0 && game_cpu >= 3) {
    if (RexSwitchSetCustomGuestThreadPlacement(3, 0xCu, -1)) {
      REXLOG_INFO("T3DOTM: placed guest thread '{}' (entry 0x{:08X}, hw_cpu {}) on 4th core (0xC@3)",
                  name ? name : "?", entry, game_cpu);
    }
  }
}
#endif

// Entry points verified for the retail XEX with SHA-256 107314b11111cef557b9bcee243b0a865c964f59cde99030c152265033934b22.
// The strong definitions trace the generated functions and forward all guest state unchanged.

// Native ARM64 LZO1X decoder hook for T3DOTM's lzo1x_decompress (0x82F79CA8, replacing 13,600 lines of scalar
// jump-table PowerPC C++ code). Callers pass (r3=src, r4=src_len, r5=dst, r6=be32_dst_len_ptr) with *r6 preloaded
// with the expected uncompressed size. Falls back cleanly to __imp__sub_82F79CA8 on any edge case.
REX_EXTERN(__imp__sub_82F79CA8);
REX_EXTERN(sub_82F79CA8) {
  const uint32_t input_address = ctx.r3.u32;
  const uint32_t input_size = ctx.r4.u32;
  const uint32_t output_address = ctx.r5.u32;
  const uint32_t size_address = ctx.r6.u32;
  const auto valid_range = [](uint32_t address, uint32_t size) {
    return address != 0 && uint64_t(address) + size <= (uint64_t{1} << 32);
  };
  if (!valid_range(size_address, sizeof(uint32_t))) {
    __imp__sub_82F79CA8(ctx, base);
    return;
  }
  const uint32_t capacity = rex::memory::load_and_swap<uint32_t>(base + size_address);
  constexpr auto max_size = uint32_t(std::numeric_limits<int>::max());
  if (input_size < 3 || input_size > max_size || capacity == 0 || capacity > (64u << 20) ||
      !valid_range(input_address, input_size) || !valid_range(output_address, capacity)) {
    __imp__sub_82F79CA8(ctx, base);
    return;
  }
  struct DecodeBuffers {
    std::vector<uint8_t> input;
    std::vector<uint8_t> output;
  };
  static thread_local DecodeBuffers scratch;
  if (scratch.input.size() < size_t(input_size) + AV_LZO_INPUT_PADDING) {
    scratch.input.resize(size_t(input_size) + AV_LZO_INPUT_PADDING);
  }
  if (scratch.output.size() < size_t(capacity) + AV_LZO_OUTPUT_PADDING) {
    scratch.output.resize(size_t(capacity) + AV_LZO_OUTPUT_PADDING);
  }
  std::memcpy(scratch.input.data(), base + input_address, input_size);
  std::memset(scratch.input.data() + input_size, 0, AV_LZO_INPUT_PADDING);
  int input_remaining = static_cast<int>(input_size);
  int output_remaining = static_cast<int>(capacity);
  const int error =
      av_lzo1x_decode(scratch.output.data(), &output_remaining, scratch.input.data(), &input_remaining);
  if (error || input_remaining) {
    __imp__sub_82F79CA8(ctx, base);
    return;
  }
  const uint32_t written = capacity - uint32_t(output_remaining);
  std::memcpy(base + output_address, scratch.output.data(), written);
  rex::memory::store_and_swap<uint32_t>(base + size_address, written);
  ctx.r3.s64 = 0;
}

REX_DEFINE_APP(t3dotm, T3dotmSwitchApp::Create)
