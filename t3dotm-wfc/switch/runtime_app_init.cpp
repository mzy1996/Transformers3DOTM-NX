// libnx startup for a frontend-launched Switch NRO.
// This must be linked directly into the executable so it overrides libnx's weak __appInit.
#include <switch.h>

extern "C" {
void __libnx_init_time(void);
void __attribute__((weak)) __nx_win_init(void);
void __attribute__((weak)) userAppInit(void);
extern u32 __nx_applet_type;
// libnx's default is 3 FS client sessions. ReX starts background threads during
// SetupEnvironment; give FS calls enough concurrent slots so an attach cannot
// hit __builtin_unreachable() in _fsObjectDispatchImpl.
extern "C" u32 __nx_fs_num_sessions = 32;

Result __appInit(void) {
  Result rc = smInitialize();
  if (R_FAILED(rc)) {
    diagAbortWithResult(rc);
  }

  // Resolve the Horizon version before optional services and before any C++ static constructors.
  if (hosversionGet() == 0) {
    rc = setsysInitialize();
    if (R_SUCCEEDED(rc)) {
      SetSysFirmwareVersion firmware;
      rc = setsysGetFirmwareVersion(&firmware);
      if (R_SUCCEEDED(rc)) {
        hosversionSet(MAKEHOSVERSION(firmware.major, firmware.minor, firmware.micro));
      }
      setsysExit();
    }
  }

  rc = appletInitialize();
  // Optional services can fail in some frontend launch modes. Do not return early:
  // FS and SDMC are required before ReX's constructors run.
  // libnx 4.12's default __appInit skips hidInitialize for Application NROs
  // (__nx_applet_type == AppletType_Application). Calling it here failed and
  // returned before fsInitialize/fsdevMountSdmc, leaving constructors to fault
  // in mkdir/stat. Mirror the default startup condition.
  if (__nx_applet_type != u32(AppletType_Application)) {
    rc = hidInitialize();
  }
  rc = timeInitialize();
  if (R_SUCCEEDED(rc)) __libnx_init_time();

  // ReX's startup constructors (stderr/crash-hook setup) create <NRO folder>/logs/rex.
  // Sphaira/forwarder NRO launches need these services mounted before __libnx_init_array.
  rc = fsInitialize();
  if (R_FAILED(rc)) diagAbortWithResult(rc);
  rc = fsdevMountSdmc();
  if (R_FAILED(rc)) diagAbortWithResult(rc);

  // The frontend's argv[0] is device-qualified (sdmc:/switch/Transformers3DOTM/...).
  // Calling libnx's __libnx_init_cwd() here reaches chdir() -> fsdev_chdir and faults
  // before main on this NRO. Keep the mount and skip only the cwd change; ReX path
  // handling below keeps the sdmc: device prefix so no default device is needed.
  if (__nx_win_init) __nx_win_init();
  if (userAppInit) userAppInit();
  return 0;
}
}
