#include "trainer_state.h"

#include <atomic>
#include <cstdint>

namespace {

// Un bit por opcion: mascara de los bool del trainer. Arrancan todos en false
// en cada ejecucion (el trainer original tampoco los guardaba).
std::atomic<uint32_t> g_t3dotm_cheats{0};

constexpr uint32_t T3dotmCheatBit(int indice) {
  return uint32_t(1) << static_cast<unsigned>(indice);
}

}  // namespace

extern "C" bool T3dotmTrainerCheatActivo(int indice) {
  if (indice < 0 || indice >= kT3dotmTrainerCheatCount) {
    return false;
  }
  return (g_t3dotm_cheats.load(std::memory_order_relaxed) & T3dotmCheatBit(indice)) != 0;
}

extern "C" void T3dotmTrainerCheatCambiar(int indice, bool activo) {
  if (indice < 0 || indice >= kT3dotmTrainerCheatCount) {
    return;
  }
  const uint32_t bit = T3dotmCheatBit(indice);
  if (activo) {
    g_t3dotm_cheats.fetch_or(bit, std::memory_order_relaxed);
  } else {
    g_t3dotm_cheats.fetch_and(~bit, std::memory_order_relaxed);
  }
}
