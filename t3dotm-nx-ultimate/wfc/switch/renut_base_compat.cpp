// Minimal symbols the latest renut base SDK's Xenos plugin references but
// the WFC app does not otherwise compile from the Renut app layer.
#include <rex/cvar.h>
#include <cstdint>

REXCVAR_DEFINE_BOOL(banjo_vblank_from_display, false, "GPU",
                    "The guest's vblanks follow the display's refreshes (WFC app compatibility; default off)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace rex::graphics {
uint64_t (*g_display_refresh_wait)(uint64_t seen, uint64_t timeout_ns) = nullptr;
}
