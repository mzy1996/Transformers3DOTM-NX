// nfsmw - deko3d renderer: each draw of the ring. See nfsmw_dk_render.h.
//
// The decisions are the Vulkan backend's (nfsmw_nativo_dibujos.cpp, Dibujar), ported as they are and in the same
// order: what can be skipped, the depth bias, the indices and the vertex ranges, the textures of each sampler, the
// constants, the framing and the specialization bits. The recording is deko3d's own: no pipeline is looked up or
// created. The shaders are bound when they change, each block of state (rasterizer, blending, color mask, depth and
// stencil, vertex input, viewport, scissor) is emitted only when it differs from what this command list last got,
// textures are bound as handles, and the three constant blocks are uniform buffers in the upload ring.
//
// Shaders: one DKSH per (library shader, specialization value masked to the bits it reads, and for a vertex shader
// the interpolators its pixel shader reads), from the DKSH cache (rex/ui/deko3d/cache_dksh.h). A vertex shader variant
// that is not there yet draws with the one that keeps every interpolator, while the exact one compiles on the
// worker; anything else missing is compiled on the spot and added to the cache, which is saved on the SD card.

#include <rex/cvar.h>
#include <rex/graphics/registers.h>
#include <rex/graphics/xenos.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>

#include <xxhash.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include <rex/ui/deko3d/compilador.h>
#include <rex/ui/deko3d/glsl.h>
#include <rex/x360/deko/render.h>
#include <rex/x360/shader_entry.h>
#include <rex/x360/xenos.h>
// The glow's bright pass variants (nfsmw_resplandor_cielo), made from the game's shader by tools/switch/dk_resplandor.py
// and not distributed. Without them the setting keeps the game's shader, as in the Vulkan build.

// The same settings as the Vulkan build's (nfsmw_nativo_dibujos.cpp): names, types and defaults.
REXCVAR_DEFINE_BOOL(nfsmw_nativo_inv_tamano_tex, true, "NFSMW",
                    "Renderizador nativo (18/09, build 164): los shaders toman 1/tamano de textura de las "
                    "constantes en vez de preguntarselo a la textura en cada muestreo con desplazamiento")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_nativo_pcf_barato, true, "NFSMW",
                    "Renderizador nativo (20/09): un solo muestreo del mapa de sombras en vez del patron 3x3 a medio "
                    "texel")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(nfsmw_nativo_sombras_sesgo_pendiente, 20, "NFSMW",
                     "Renderizador nativo (25/09, build 181): desplazamiento de profundidad por pendiente en el mapa de "
                     "sombras, en decimas (20 = 2,0). Quita el acne. Se cambia en marcha")
    .range(0, 200);
REXCVAR_DEFINE_INT32(nfsmw_nativo_sombras_sesgo_constante, 0, "NFSMW",
                     "Renderizador nativo (25/09, build 181): desplazamiento de profundidad constante en el mapa de "
                     "sombras, en miles de unidades de 24 bits (1 = 1000). 0 = sin constante. Se cambia en marcha")
    .range(0, 1000);
REXCVAR_DEFINE_BOOL(nfsmw_nativo_saltar_invisibles, true, "NFSMW",
                    "Renderizador nativo (20/09): saltarse los dibujos que no pueden cambiar ni un pixel (mezcla que "
                    "copia el destino, o prueba de alfa con la funcion NUNCA)");
REXCVAR_DEFINE_BOOL(nfsmw_nativo_sin_desenfoque, true, "NFSMW",
                    "Quitar el desenfoque radial de la composicion final. Son 7 de los 12 muestreos del "
                    "unico cuadrilatero a pantalla completa del posproceso (1,5-2,0 ms reales). Se pierde "
                    "el difuminado de los bordes al acelerar y con el NOS: la imagen queda mas nitida");
REXCVAR_DEFINE_BOOL(nfsmw_nativo_z_temprana, true, "NFSMW",
                    "Renderizador nativo (20/09): en los dibujos que prueban la profundidad pero NO la "
                    "escriben (humo, particulas, cristales, calcomanias), declarar EarlyFragmentTests en el "
                    "pixel shader para que la GPU pruebe la profundidad ANTES de sombrear en vez de despues");
REXCVAR_DEFINE_BOOL(nfsmw_nativo_cielo_aplazado, true, "NFSMW",
                    "Renderizador nativo (22/09): aplazar el dibujo del cielo hasta despues de los opacos "
                    "del mismo pase, en vez de dibujarlo el primero sobre un Z-buffer vacio. Es un solo "
                    "dibujo opaco que prueba la profundidad y no la escribe, asi que la imagen es identica");
REXCVAR_DEFINE_BOOL(nfsmw_dk_constantes_por_diferencias, true, "NFSMW",
                    "deko3d: las constantes de los shaders se mandan por diferencias (solo los registros que cambiaron, "
                    "dentro de la lista de comandos) en vez de copiar el bloque entero en cada dibujo. false = copiar")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_nativo_sin_ps_sin_color, true, "NFSMW",
                    "Renderizador nativo (17/09, build 157): en los dibujos que no escriben ningun color, sin etapa de "
                    "fragmentos si el pixel shader no puede descartar pixeles");
// Defined in nfsmw_dk_destinos.cpp (the game hooks read them too).
REXCVAR_DECLARE(bool, nfsmw_sombras_sin_vegetacion);
REXCVAR_DECLARE(bool, nfsmw_dk_perfil_barrera);
REXCVAR_DECLARE(bool, nfsmw_dk_perfil_variantes);
REXCVAR_DECLARE(bool, nfsmw_nativo_ps_solo_alfa);
// deko3d only.
REXCVAR_DEFINE_BOOL(nfsmw_dk_compilar_en_fondo, true, "NFSMW",
                    "deko3d: la variante exacta de un vertex shader que no esta en la cache se compila en segundo "
                    "plano; mientras, dibuja la que conserva todos los interpoladores. false = se compila en el acto")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_dk_diag_depth_always, false, "NFSMW",
                    "DIAGNOSTICO v220: fuerza la comparacion de profundidad a ALWAYS en todos los dibujos "
                    "deko3d. Sirve solo para comprobar si los huecos negros de 3C2/3D5g2 los causa la "
                    "comparacion de profundidad; rompe el orden de occlusion. No dejar activo.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_dk_diag_no_texture_sign, false, "NFSMW",
                    "DIAGNOSTICO v221: desactiva toda decodificacion TextureSign (gamma, unsigned-biased y "
                    "signed) en los shaders deko3d, manteniendo la comparacion de profundidad real. Sirve "
                    "solo para comprobar si la capa negra depende de la ruta de signo/gamma. No dejar activo.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_dk_diag_no_stencil, false, "NFSMW",
                    "DIAGNOSTICO v222: desactiva stencilTestEnable en los dibujos deko3d, manteniendo la "
                    "profundidad real y la decodificacion TextureSign normales. Sirve solo para comprobar si "
                    "la capa negra depende de que el stencil test rechace geometria. No dejar activo.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_dk_diag_skip_prepass, true, "NFSMW",
                    "DIAGNOSTICO v223 (XMOW/gears2/Gears-NX): salta el depth prepass de la escena a pitch 1040 "
                    "(modo EDRAM 5, y modo 4 con las mascaras de color a cero). El pase base escribe su propia "
                    "profundidad. XMOW/gears2 lo usan porque el prepass y el pase base no coinciden bit a bit "
                    "con GEQUAL y dejan el mundo negro. No dejar activo hasta confirmar el resultado.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_dk_diag_skip_ps55d770, false, "NFSMW",
                    "DIAGNOSTICO v224: salta los dibujos con PS 55D770DA1704CC4E (el material con clip que en "
                    "v223 tapa pixeles ya coloreados de 3C2 con negro). Sirve para confirmar que ese material "
                    "es la capa negra restante; no es una solucion final.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_dk_diag_45a_clear_white, false, "NFSMW",
                    "v233 DIAGNOSTICO: limpia el objetivo 45A a blanco antes del primer draw de luz PS 6D58. "
                    "El pase usa mezcla min(SrcColor,DstColor); si el clear real es negro, la luz nunca puede subir. "
                    "Solo prueba; no dejar activo si no es la causa.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_dk_diag_skip_ps52929, false, "NFSMW",
                    "v238 DIAGNOSTICO: salta el shader HUD 52929C43BD38C3AB (2D0, sin textura, mezcla alfa). "
                    "En v237 pinta la banda negra derecha que tapa la escena; comprobar si es la capa HUD.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_dk_diag_clear_menu_depth_each_frame, false, "NFSMW",
                    "v245: limpia una vez por fotograma el depth 2D0 del menu (base 000, fmt 1, pitch 1280). "
                    "Sin eso queda el depth del elemento seleccionado anterior y todos los brillos A40DE pasan.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_dk_diag_invalidate_textures_each_frame, false, "NFSMW",
                    "v239 DIAGNOSTICO: incrementa generacion_texturas_ una vez por fotograma para refrescar "
                    "todas las entradas de cache_fetch_ (prueba del resaltado viejo del menu).")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DECLARE(bool, t3dotm_debug_probes);

namespace rex::x360 {
namespace {

namespace gr = rex::graphics;
namespace xenos = rex::graphics::xenos;

constexpr uint32_t kSpecInvTamanoTex = uint32_t(1) << 9;
// T3DOTM shaders guard t3dotmDecodeTextureGamma with `g_SpecConstants() & 0x400u`; the per-sampler 4-bit gamma masks
// live in shared words 124/125 (bytes 496..503). v84 fills them from the fetch constants' TextureSign fields
// (sign_x/y/z/w = kGamma -> bit 0/1/2/3 of the sampler's nibble) and sets the guard bit when any sampler is gamma.
constexpr uint32_t kSpecGammaTex = uint32_t(1) << 10;
constexpr uint32_t kSpecSignedFetch = uint32_t(1) << 11;
constexpr uint32_t kSpecPcfBarato = uint32_t(1) << 15;
constexpr uint32_t kSpecFuncionAlfaDesplazamiento = 16;
// SPEC_CONSTANT_SIN_DESENFOQUE (shader_common.h): the final composite without its radial blur.
constexpr uint32_t kSpecSinDesenfoque = uint32_t(1) << 19;
// The containers the Vulkan backend singles out by fingerprint: the race's final composite (p_000139) and the
// glow's bright pass (p_000094).
constexpr uint64_t kHuellaComposicion = 0x19C0C358044A29BFull;
constexpr uint64_t kHuellaBrightPass = 0xE849A9F6D3323B87ull;
// Pixel shader variants (ShaderDe's variante_ps, in the DKSH cache key): the GLSL with
// layout(early_fragment_tests) (the Vulkan path's kSpecZTemprana, which patches the SPIR-V), and the bright pass
// replaced by its natural or soft variant.
// nfsmw_nativo_cielo_aplazado: the sky's pixel shader (the only one whose constant table names CloudIntensity and
// SkyAlphaTag), the dome's index count (160 triangles) and the frames the guard watches.
constexpr uint64_t kHuellaCielo = 0x28AA3CDAC6C19705ull;
constexpr uint32_t kIndicesDomoCielo = 480;
constexpr uint64_t kCieloFotogramasPrueba = 90;
// SPEC_CONSTANT_SOMBRA_MINIMO (shader_common.h): tfetch2DSombraMin takes the minimum with its pair (binding 16 + R).
constexpr uint32_t kSpecSombraMinimo = uint32_t(1) << 23;
constexpr uint32_t kLadoSombrasDibujos = 1600;  // a depth-only target this wide is the shadow map
constexpr uint16_t kSwizzleParejaSombra = 0;    // kSwizzleRRRR (nfsmw_dk_texturas.cpp): depth in every channel
constexpr uint32_t kVarianteZTemprana = 1;
constexpr uint32_t kVarianteResplandorNatural = 2;
constexpr uint32_t kVarianteResplandorSuave = 4;
constexpr uint32_t kPalabraInvTamano = 90;
constexpr uint32_t kMaxVerticesPorDibujo = uint32_t(1) << 20;
constexpr uint32_t kUboBytesVs = 256 * 16;
// The game uses all 256 Xenos pixel constants (T3DOTM: same size the T3DOTM build expands the SDK to).
constexpr uint32_t kUboBytesPs = 256 * 16;
// T3DOTM's translated shaders append per-sampler gamma masks after the 31 original float4s.
constexpr uint32_t kUboBytesCompartidas = 32 * 16;
constexpr uint32_t kTodasLasSalidas = ~0u;

// The 16-byte registers of [desde, hasta) (bytes) that differ from `sombra` are pushed into the block at `bloque` and
// copied to `sombra`; runs of changed registers go in one push. Returns the registers pushed.
uint32_t EmpujarDiferencias(DkCmdBuf cmd, DkGpuAddr bloque, uint32_t tam_bloque, const uint32_t* actual,
                            uint32_t* sombra, uint32_t desde, uint32_t hasta, uint64_t& empujes) {
  auto iguales = [&](uint32_t r) {
    uint64_t a[2], b[2];
    std::memcpy(a, actual + r * 4, 16);
    std::memcpy(b, sombra + r * 4, 16);
    return a[0] == b[0] && a[1] == b[1];
  };
  uint32_t empujados = 0;
  const uint32_t fin = hasta / 16;
  for (uint32_t r = desde / 16; r < fin;) {
#if defined(__aarch64__)
    // Four registers (64 bytes) at a time while they are all equal: most of the block does not change between draws.
    while (r + 4 <= fin) {
      const uint8_t* a = reinterpret_cast<const uint8_t*>(actual + r * 4);
      const uint8_t* b = reinterpret_cast<const uint8_t*>(sombra + r * 4);
      const uint8x16_t d = vorrq_u8(vorrq_u8(veorq_u8(vld1q_u8(a), vld1q_u8(b)), veorq_u8(vld1q_u8(a + 16), vld1q_u8(b + 16))),
                                    vorrq_u8(veorq_u8(vld1q_u8(a + 32), vld1q_u8(b + 32)), veorq_u8(vld1q_u8(a + 48), vld1q_u8(b + 48))));
      if (vmaxvq_u8(d) != 0) {
        break;
      }
      r += 4;
    }
    if (r >= fin) {
      break;
    }
#endif
    if (iguales(r)) {
      ++r;
      continue;
    }
    uint32_t f = r + 1;
    while (f < fin && !iguales(f)) {
      ++f;
    }
    const uint32_t bytes = (f - r) * 16;
    dkCmdBufPushConstants(cmd, bloque, tam_bloque, r * 16, bytes, actual + r * 4);
    std::memcpy(sombra + r * 4, actual + r * 4, bytes);
    empujados += f - r;
    ++empujes;
    r = f;
  }
  return empujados;
}

// The per-fetch cache's slot: a multiply-xor mix of the six words of a texture fetch constant (it was an XXH3 call per
// sampler per draw; the slot is checked against the whole words anyway).
inline uint64_t ClaveFetch(const uint32_t* f) {
  uint64_t a, b, c;
  std::memcpy(&a, f, 8);
  std::memcpy(&b, f + 2, 8);
  std::memcpy(&c, f + 4, 8);
  uint64_t h = (a ^ 0x9E3779B97F4A7C15ull) * 0xBF58476D1CE4E5B9ull;
  h = (h ^ (h >> 31) ^ b) * 0x94D049BB133111EBull;
  h = (h ^ (h >> 29) ^ c) * 0xBF58476D1CE4E5B9ull;
  return h ^ (h >> 32);
}

// layout(early_fragment_tests) in the GLSL of a pixel shader: before its first declaration, after every preprocessor
// line (SPIRV-Cross puts an #extension under #version, and no declaration may come before an #extension).
void DeclararZTemprana(std::string& glsl) {
  size_t pos = glsl.find("\nlayout(");
  if (pos == std::string::npos) {
    pos = glsl.find("\nvoid main(");
  }
  glsl.insert(pos == std::string::npos ? glsl.size() : pos + 1, "layout(early_fragment_tests) in;\n");
}

// The 16-bit indices of a draw with NEON, 16 per iteration (the Vulkan backend's IndicesDe16Neon, checked there
// against the plain loop). With kEscribir false only their minimum and maximum (the draw's vertex range, before the
// upload space is known); with true they are also written to `salida`, the store or the ring (CPU-uncached: written
// once, in order).
template <bool kEscribir>
void IndicesDe16(const uint8_t* datos, uint32_t cuenta, uint16_t* salida, bool girar, uint32_t& minimo,
                 uint32_t& maximo) {
  uint32_t i = 0;
  uint32_t mn = 0xFFFF;
  uint32_t mx = 0;
#if defined(__aarch64__)
  if (cuenta >= 16) {
    uint16x8_t min_a = vdupq_n_u16(0xFFFF);
    uint16x8_t min_b = min_a;
    uint16x8_t max_a = vdupq_n_u16(0);
    uint16x8_t max_b = max_a;
    if (girar) {
      for (; i + 16 <= cuenta; i += 16) {
        const uint16x8_t a = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(datos + size_t(i) * 2)));
        const uint16x8_t b = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(datos + size_t(i) * 2 + 16)));
        if constexpr (kEscribir) {
          vst1q_u16(salida + i, a);
          vst1q_u16(salida + i + 8, b);
        }
        min_a = vminq_u16(min_a, a);
        min_b = vminq_u16(min_b, b);
        max_a = vmaxq_u16(max_a, a);
        max_b = vmaxq_u16(max_b, b);
      }
    } else {
      for (; i + 16 <= cuenta; i += 16) {
        const uint16x8_t a = vreinterpretq_u16_u8(vld1q_u8(datos + size_t(i) * 2));
        const uint16x8_t b = vreinterpretq_u16_u8(vld1q_u8(datos + size_t(i) * 2 + 16));
        if constexpr (kEscribir) {
          vst1q_u16(salida + i, a);
          vst1q_u16(salida + i + 8, b);
        }
        min_a = vminq_u16(min_a, a);
        min_b = vminq_u16(min_b, b);
        max_a = vmaxq_u16(max_a, a);
        max_b = vmaxq_u16(max_b, b);
      }
    }
    mn = vminvq_u16(vminq_u16(min_a, min_b));
    mx = vmaxvq_u16(vmaxq_u16(max_a, max_b));
  }
#endif
  for (; i < cuenta; ++i) {
    uint16_t v;
    std::memcpy(&v, datos + size_t(i) * 2, 2);
    if (girar) {
      v = std::byteswap(v);
    }
    if constexpr (kEscribir) {
      salida[i] = v;
    }
    mn = std::min<uint32_t>(mn, v);
    mx = std::max<uint32_t>(mx, v);
  }
  minimo = mn;
  maximo = mx;
}

// The other index cases as 32 bits: 32-bit indices (24 significant bits), any byte order, the restart index (written
// as 0xFFFFFFFF, deko3d's restart value) and the index offset (VGT_INDX_OFFSET). minimo > maximo: restarts only.
template <bool kEscribir>
void IndicesDe32(const uint8_t* datos, uint32_t cuenta, bool indices32, xenos::Endian orden, bool reinicio,
                 uint32_t indice_reinicio, uint32_t desplazamiento, uint32_t* salida, uint32_t& minimo,
                 uint32_t& maximo) {
  uint32_t mn = UINT32_MAX, mx = 0;
  for (uint32_t i = 0; i < cuenta; ++i) {
    uint32_t v;
    if (indices32) {
      uint32_t crudo;
      std::memcpy(&crudo, datos + size_t(i) * 4, 4);
      v = xenos::GpuSwap(crudo, orden) & 0xFFFFFF;
    } else {
      uint16_t crudo;
      std::memcpy(&crudo, datos + size_t(i) * 2, 2);
      v = xenos::GpuSwap(crudo, orden);
    }
    if (reinicio && v == indice_reinicio) {
      if constexpr (kEscribir) {
        salida[i] = UINT32_MAX;
      }
      continue;
    }
    v = (v + desplazamiento) & 0xFFFFFF;
    mn = std::min(mn, v);
    mx = std::max(mx, v);
    if constexpr (kEscribir) {
      salida[i] = v;
    }
  }
  minimo = mn;
  maximo = mx;
}

// The Xbox 360 vertex format as deko3d's attribute size and type (FormatoAtributo in the Vulkan backend). false if
// it is not supported.
bool AtributoDe(uint32_t formato, bool entrada_entera, bool con_signo, bool entero, DkVtxAttribSize& tamano,
                DkVtxAttribType& tipo, bool& r11g11b10) {
  r11g11b10 = false;
  const DkVtxAttribType normal = entrada_entera ? (con_signo ? DkVtxAttribType_Sint : DkVtxAttribType_Uint)
                                 : entero       ? (con_signo ? DkVtxAttribType_Sscaled : DkVtxAttribType_Uscaled)
                                                : (con_signo ? DkVtxAttribType_Snorm : DkVtxAttribType_Unorm);
  const DkVtxAttribType coma = entrada_entera ? DkVtxAttribType_Uint : DkVtxAttribType_Float;
  switch (formato) {
    case 6:  // k_8_8_8_8
      tamano = DkVtxAttribSize_4x8;
      tipo = normal;
      return true;
    case 7:  // k_2_10_10_10
      tamano = DkVtxAttribSize_10_10_10_2;
      tipo = normal;
      return true;
    case 16:  // k_10_11_11: a packed normal the shader decodes itself
      if (!entrada_entera) {
        return false;
      }
      r11g11b10 = true;
      tamano = DkVtxAttribSize_1x32;
      tipo = DkVtxAttribType_Uint;
      return true;
    case 25:  // k_16_16
      tamano = DkVtxAttribSize_2x16;
      tipo = normal;
      return true;
    case 26:  // k_16_16_16_16
      tamano = DkVtxAttribSize_4x16;
      tipo = normal;
      return true;
    case 31:  // k_16_16_FLOAT
    case 32:  // k_16_16_16_16_FLOAT
      if (entrada_entera) {
        return false;
      }
      tamano = formato == 31 ? DkVtxAttribSize_2x16 : DkVtxAttribSize_4x16;
      tipo = DkVtxAttribType_Float;
      return true;
    case 33:  // k_32
    case 34:  // k_32_32
    case 35:  // k_32_32_32_32
      if (!entrada_entera) {
        return false;
      }
      tamano = formato == 33 ? DkVtxAttribSize_1x32 : formato == 34 ? DkVtxAttribSize_2x32 : DkVtxAttribSize_4x32;
      tipo = con_signo ? DkVtxAttribType_Sint : DkVtxAttribType_Uint;
      return true;
    // Floats: a uint4 input reinterprets the bits (asfloat in the shader).
    case 36:  // k_32_FLOAT
      tamano = DkVtxAttribSize_1x32;
      tipo = coma;
      return true;
    case 37:  // k_32_32_FLOAT
      tamano = DkVtxAttribSize_2x32;
      tipo = coma;
      return true;
    case 57:  // k_32_32_32_FLOAT
      tamano = DkVtxAttribSize_3x32;
      tipo = coma;
      return true;
    case 38:  // k_32_32_32_32_FLOAT
      tamano = DkVtxAttribSize_4x32;
      tipo = coma;
      return true;
    default:
      return false;
  }
}

// Xenos blend factor -> deko3d (the Vulkan backend's kFactores).
DkBlendFactor FactorDe(uint32_t f) {
  switch (f) {
    case 1: return DkBlendFactor_One;
    case 4: return DkBlendFactor_SrcColor;
    case 5: return DkBlendFactor_InvSrcColor;
    case 6: return DkBlendFactor_SrcAlpha;
    case 7: return DkBlendFactor_InvSrcAlpha;
    case 8: return DkBlendFactor_DstColor;
    case 9: return DkBlendFactor_InvDstColor;
    case 10: return DkBlendFactor_DstAlpha;
    case 11: return DkBlendFactor_InvDstAlpha;
    case 12: return DkBlendFactor_ConstColor;
    case 13: return DkBlendFactor_InvConstColor;
    case 14: return DkBlendFactor_ConstAlpha;
    case 15: return DkBlendFactor_InvConstAlpha;
    case 16: return DkBlendFactor_SrcAlphaSaturate;
    default: return DkBlendFactor_Zero;
  }
}

// Xenos blend op: 0 add, 1 subtract, 2 min, 3 max, 4 reverse subtract (which deko3d has).
DkBlendOp OperacionDe(uint32_t op) {
  switch (op) {
    case 1: return DkBlendOp_Sub;
    case 2: return DkBlendOp_Min;
    case 3: return DkBlendOp_Max;
    case 4: return DkBlendOp_RevSub;
    default: return DkBlendOp_Add;
  }
}

template <class T>
bool Iguales(const T& a, const T& b) {
  return std::memcmp(&a, &b, sizeof(T)) == 0;
}

template <class T>
T Ceros() {
  T t;
  std::memset(&t, 0, sizeof(t));
  return t;
}

}  // namespace

// ---- Vertex input (the Vulkan backend's EntradaDe, ClaveEntrada and CalcularEntrada)

uint64_t RenderDk::ClaveEntrada(const PeticionDibujo& p) const {
  const EntradaShader& vs = *p.vs;
  const auto& parcheado = p.vs_microcodigo;
  if (parcheado.size() != vs.microcodigo.size() || vs.elementos.size() > 32) {
    return 0;
  }
  std::array<uint32_t, 32 * 6> palabras;
  size_t n = 0;
  for (const ElementoVertice& elemento : vs.elementos) {
    const size_t i = size_t(elemento.instruccion) * 3;
    if (i + 2 >= parcheado.size()) {
      return 0;
    }
    palabras[n++] = (uint32_t(elemento.instruccion) << 16) | (uint32_t(elemento.uso) << 8) | elemento.indice_uso;
    palabras[n++] = vs.microcodigo[i];
    palabras[n++] = vs.microcodigo[i + 1];
    palabras[n++] = parcheado[i];
    palabras[n++] = parcheado[i + 1];
    palabras[n++] = parcheado[i + 2];
  }
  const uint64_t clave = XXH3_64bits_withSeed(palabras.data(), n * sizeof(uint32_t), uint64_t(uintptr_t(p.vs)));
  return clave ? clave : 1;
}

const EntradaVerticesDk* RenderDk::EntradaDe(const PeticionDibujo& p) {
  if (entrada_generacion_ == p.generacion_vs && entrada_vs_ == p.vs) {
    return entrada_actual_;
  }
  entrada_generacion_ = p.generacion_vs;
  entrada_vs_ = p.vs;
  const uint64_t clave = ClaveEntrada(p);
  if (clave) {
    if (const auto it = entradas_.find(clave); it != entradas_.end()) {
      entrada_actual_ = it->second.get();
      return entrada_actual_;
    }
  }
  auto entrada = std::make_unique<EntradaVerticesDk>();
  if (!CalcularEntrada(p, *entrada)) {
    entrada_actual_ = nullptr;
    return nullptr;
  }
  entrada_actual_ = entrada.get();
  if (clave && entradas_.size() < 4096) {
    entradas_.emplace(clave, std::move(entrada));
  } else {
    // Without a key it is kept anyway (the pointer must stay valid while it is the current one).
    entradas_.emplace(uint64_t(uintptr_t(entrada_actual_)) | (uint64_t(1) << 63), std::move(entrada));
  }
  return entrada_actual_;
}

bool RenderDk::CalcularEntrada(const PeticionDibujo& p, EntradaVerticesDk& entrada) {
  const EntradaShader& vs = *p.vs;
  entrada.remapeos.fill(kRemapeoIdentidad);
  const auto& parcheado = p.vs_microcodigo;
  if (parcheado.size() != vs.microcodigo.size()) {
    return Rechazar(20, "el VS del anillo no tiene la longitud del contenedor");
  }
  for (DkVtxAttribState& a : entrada.atributos) {
    a = Ceros<DkVtxAttribState>();
    a.isFixed = 1;  // a location the declaration does not give reads a constant
    a.size = DkVtxAttribSize_4x32;
    a.type = DkVtxAttribType_Float;
  }
  uint32_t ubicaciones_usadas = 0;
  for (const ElementoVertice& elemento : vs.elementos) {
    const uint32_t registro = (vs.microcodigo[size_t(elemento.instruccion) * 3] >> 12) & 0x3F;
    const uint32_t original = vs.microcodigo[size_t(elemento.instruccion) * 3 + 1] & 0xFFF;
    size_t q = SIZE_MAX;
    for (const ElementoVertice& otro : vs.elementos) {
      const size_t i = size_t(otro.instruccion) * 3;
      if (((parcheado[i] >> 12) & 0x3F) != registro || (parcheado[i] & 0x1F) != 0) {
        continue;
      }
      if (q == SIZE_MAX) {
        q = i;
      }
      if (MascaraEscrita(parcheado[i + 1] & 0xFFF) == MascaraEscrita(original)) {
        q = i;  // the one that writes the same components
        break;
      }
    }
    if (q == SIZE_MAX) {
      return Rechazar(21, "fetch de vertices no encontrado en el VS parcheado");
    }
    const uint32_t d0 = parcheado[q], d1 = parcheado[q + 1], d2 = parcheado[q + 2];
    const uint32_t ranura = ((d0 >> 20) & 0x1F) * 3 + ((d0 >> 25) & 0x3);
    const uint32_t formato = (d1 >> 16) & 0x3F;
    const uint32_t zancada = (d2 & 0xFF) * 4;
    const int32_t offset = (int32_t(d2 << 1) >> 9) * 4;
    const int32_t ubicacion = UbicacionDeUso(elemento.uso, elemento.indice_uso);
    if (ubicacion < 0 || ubicacion >= 16 || ((ubicaciones_usadas >> ubicacion) & 0x1)) {
      Avisar(22, "elemento de vertices sin ubicacion libre en el shader: se omite");
      continue;
    }
    DkVtxAttribSize tamano;
    DkVtxAttribType tipo;
    bool r11g11b10 = false;
    if (!AtributoDe(formato, EntradaEntera(elemento.uso), (d1 >> 12) & 0x1, (d1 >> 13) & 0x1, tamano, tipo,
                    r11g11b10)) {
      return Rechazar(300 + formato, "formato de vertice todavia no soportado");
    }
    if (r11g11b10) {
      entrada.especializacion |= 0x1;
    }
    if (offset < 0 || offset >= (1 << 14)) {
      return Rechazar(24, "offset de vertice negativo o demasiado grande");
    }
    uint32_t enlace = 0;
    while (enlace < entrada.enlaces.size() && entrada.enlaces[enlace].ranura != ranura) {
      ++enlace;
    }
    if (enlace == entrada.enlaces.size()) {
      if (enlace >= 16) {
        return Rechazar(9, "demasiados streams de vertices");
      }
      entrada.enlaces.push_back({ranura, zancada});
    } else if (!entrada.enlaces[enlace].zancada) {
      entrada.enlaces[enlace].zancada = zancada;
    }
    DkVtxAttribState& a = entrada.atributos[uint32_t(ubicacion)];
    a = Ceros<DkVtxAttribState>();
    a.bufferId = enlace;
    a.isFixed = 0;
    a.offset = uint32_t(offset);
    a.size = tamano;
    a.type = tipo;
    entrada.n_atributos = std::max(entrada.n_atributos, uint32_t(ubicacion) + 1);
    entrada.remapeos[uint32_t(ubicacion)] = CodigoRemapeo(original, d1 & 0xFFF);
    entrada.lista.push_back({uint32_t(ubicacion), enlace, uint32_t(offset)});
    ubicaciones_usadas |= uint32_t(1) << ubicacion;
  }
  for (size_t b = 0; b < entrada.enlaces.size(); ++b) {
    // A zero stride is legal: every vertex of the stream fetches the same address (Dibujar uploads the span its
    // attributes read instead of vertices * stride).
    entrada.estado_bufers[b] = {entrada.enlaces[b].zancada, 0};
  }
  return true;
}

// ---- RectangleList (type 8): post-VS expansion (see rectangle_spirv.h)

RenderDk::VsRectangulo* RenderDk::RectanguloDe(const EntradaShader& original) {
  auto& puntero = rectangulos_[&original];
  if (puntero) {
    return puntero.get();
  }
  auto nuevo = std::make_unique<VsRectangulo>();
  const std::vector<uint32_t> espirv(original.spirv.begin(), original.spirv.end());
  nuevo->expansion = ExpandRectangleShader(espirv);
  if (nuevo->expansion.words.empty()) {
    nuevo->fallo = true;
    REXLOG_WARN("[deko3d] RectangleList: VS n{} huella {:016X} con interfaz no soportada ({} palabras SPIR-V)",
                original.numero, original.huella, espirv.size());
    Avisar(108, "VS de RectangleList con interfaz no soportada");
    puntero = std::move(nuevo);
    return puntero.get();
  }
  nuevo->entrada = original;
  nuevo->entrada.spirv = nuevo->expansion.words;  // persistent: the vector lives in this cached object
  REXLOG_INFO("[deko3d] RectangleList: VS n{} envuelto ({} -> {} palabras SPIR-V, {} entradas)", original.numero,
              espirv.size(), nuevo->expansion.words.size(), nuevo->expansion.inputs.size());
  puntero = std::move(nuevo);
  return puntero.get();
}

const EntradaVerticesDk* RenderDk::EntradaRectangulo(const EntradaVerticesDk& original,
                                                     const RectangleShader& expansion) {
  if (entradas_rectangulo_fallidas_.count(&original)) {
    return nullptr;
  }
  if (const auto it = entradas_rectangulo_.find(&original); it != entradas_rectangulo_.end()) {
    return it->second.get();
  }
  auto nueva = std::make_unique<EntradaVerticesDk>();
  nueva->remapeos = original.remapeos;
  nueva->especializacion = original.especializacion;
  for (DkVtxAttribState& a : nueva->atributos) {
    a = Ceros<DkVtxAttribState>();
    a.isFixed = 1;
    a.size = DkVtxAttribSize_4x32;
    a.type = DkVtxAttribType_Float;
  }
  nueva->enlaces = original.enlaces;
  for (EntradaVerticesDk::Enlace& enlace : nueva->enlaces) {
    enlace.zancada *= 3;
  }
  for (size_t b = 0; b < nueva->enlaces.size(); ++b) {
    nueva->estado_bufers[b] = {nueva->enlaces[b].zancada, 0};
  }
  bool ok = true;
  for (const auto& mapeo : expansion.inputs) {
    const uint32_t origen = mapeo[0];
    const EntradaVerticesDk::Atributo* atributo = nullptr;
    for (const EntradaVerticesDk::Atributo& a : original.lista) {
      if (a.ubicacion == origen) {
        atributo = &a;
        break;
      }
    }
    if (!atributo || origen >= 16 || original.atributos[origen].isFixed) {
      ok = false;
      break;
    }
    const DkVtxAttribState& base = original.atributos[origen];
    const uint32_t zancada = original.enlaces[atributo->enlace].zancada;
    for (uint32_t c = 0; c < 3; ++c) {
      const uint32_t ubicacion = mapeo[c + 1];
      if (ubicacion >= 16) {
        ok = false;
        break;
      }
      if (base.offset + c * zancada >= (1u << 14)) {  // DkVtxAttribState::offset is a 14-bit field
        ok = false;
        break;
      }
      DkVtxAttribState estado = base;
      estado.bufferId = atributo->enlace;
      estado.offset = base.offset + c * zancada;
      nueva->atributos[ubicacion] = estado;
      // remapecos stays the guest VS's (the wrapped body reads g_InputRemap at its original Locations; new
      // Locations may coincide with other guest Locations, so they must not overwrite them).
      nueva->lista.push_back({ubicacion, atributo->enlace, estado.offset});
      nueva->n_atributos = std::max(nueva->n_atributos, ubicacion + 1);
    }
    if (!ok) {
      break;
    }
  }
  if (!ok) {
    REXLOG_WARN("[deko3d] RectangleList: la entrada de vertices no encaja con la expansion del VS ({} entradas, {} "
                "atributos)",
                expansion.inputs.size(), original.lista.size());
    entradas_rectangulo_fallidas_.insert(&original);
    return nullptr;
  }
  EntradaVerticesDk* resultado = nueva.get();
  entradas_rectangulo_.emplace(&original, std::move(nueva));
  return resultado;
}

// ---- Framing (the Vulkan backend's CalcularEncuadre; deko3d receives the same numbers: its clip-space y points
// up like Direct3D's, and the library is compiled without -fvk-invert-y). viewport = {x, y, width, height, near,
// far}; the height may come out negative (a flipped target): the recording turns that into a viewport swizzle.

uint32_t RenderDk::CalcularEncuadre(const uint32_t* r, uint32_t vte, bool sin_recorte, uint32_t modo_sc,
                                    float viewport[6], float ndc[4], DkScissor& tijera) {
  float escala_x = (vte & 0x1) ? Flotante(r[gr::XE_GPU_REG_PA_CL_VPORT_XSCALE]) : 1.0f;
  float centro_x = (vte & 0x2) ? Flotante(r[gr::XE_GPU_REG_PA_CL_VPORT_XOFFSET]) : 0.0f;
  float escala_y = (vte & 0x4) ? Flotante(r[gr::XE_GPU_REG_PA_CL_VPORT_YSCALE]) : 1.0f;
  float centro_y = (vte & 0x8) ? Flotante(r[gr::XE_GPU_REG_PA_CL_VPORT_YOFFSET]) : 0.0f;
  const float escala_z = (vte & 0x10) ? Flotante(r[gr::XE_GPU_REG_PA_CL_VPORT_ZSCALE]) : 1.0f;
  const float centro_z = (vte & 0x20) ? Flotante(r[gr::XE_GPU_REG_PA_CL_VPORT_ZOFFSET]) : 0.0f;
  const uint32_t ventana = r[gr::XE_GPU_REG_PA_SC_WINDOW_OFFSET];
  const int32_t ventana_x = int32_t((ventana & 0x7FFF) << 17) >> 17;
  const int32_t ventana_y = int32_t(((ventana >> 16) & 0x7FFF) << 17) >> 17;
  if ((modo_sc >> 16) & 0x1) {
    centro_x += float(ventana_x);
    centro_y += float(ventana_y);
  }
  if (pase_escala_ != 1.0f) {
    escala_x *= pase_escala_;
    centro_x *= pase_escala_;
    escala_y *= pase_escala_;
    centro_y *= pase_escala_;
  }
  viewport[0] = centro_x - std::abs(escala_x);
  viewport[2] = 2.0f * std::abs(escala_x);
  // A negative YSCALE (the D3D norm) gives a positive height; a positive one, an inverted height.
  viewport[1] = centro_y + escala_y;
  viewport[3] = -2.0f * escala_y;
  if (!((r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL] >> 19) & 0x1)) {
    Avisar(14, "espacio de recorte OpenGL (dx_clip_space_def = 0): Z sin ajustar");
  }
  viewport[4] = std::clamp(centro_z, 0.0f, 1.0f);
  viewport[5] = std::clamp(centro_z + escala_z, 0.0f, 1.0f);
  ndc[0] = 1.0f;
  ndc[1] = 1.0f;
  ndc[2] = 0.0f;
  ndc[3] = 0.0f;
  const uint32_t pase_ancho = g_.pase_ancho, pase_alto = g_.pase_alto;
  if (sin_recorte) {
    const float ancho = float(pase_ancho);
    const float alto = float(pase_alto);
    ndc[0] = escala_x * 2.0f / ancho;
    ndc[2] = (centro_x - ancho * 0.5f) * 2.0f / ancho;
    ndc[1] = -escala_y * 2.0f / alto;
    ndc[3] = -(centro_y - alto * 0.5f) * 2.0f / alto;
    viewport[0] = 0.0f;
    viewport[1] = 0.0f;
    viewport[2] = ancho;
    viewport[3] = alto;
  }
  tijera = DkScissor{};
  if (viewport[2] < 1.0f || std::abs(viewport[3]) < 1.0f) {
    return 1;
  }
  const uint32_t tl = r[gr::XE_GPU_REG_PA_SC_WINDOW_SCISSOR_TL];
  const uint32_t br = r[gr::XE_GPU_REG_PA_SC_WINDOW_SCISSOR_BR];
  int32_t x0 = int32_t(tl & 0x3FFF), y0 = int32_t((tl >> 16) & 0x3FFF);
  int32_t x1 = int32_t(br & 0x3FFF), y1 = int32_t((br >> 16) & 0x3FFF);
  if (!((tl >> 31) & 0x1)) {
    x0 += ventana_x;
    y0 += ventana_y;
    x1 += ventana_x;
    y1 += ventana_y;
  }
  if (pase_escala_ != 1.0f) {
    x0 = int32_t(std::floor(float(x0) * pase_escala_));
    y0 = int32_t(std::floor(float(y0) * pase_escala_));
    x1 = int32_t(std::ceil(float(x1) * pase_escala_));
    y1 = int32_t(std::ceil(float(y1) * pase_escala_));
  }
  x0 = std::clamp(x0, 0, int32_t(pase_ancho));
  x1 = std::clamp(x1, 0, int32_t(pase_ancho));
  y0 = std::clamp(y0, 0, int32_t(pase_alto));
  y1 = std::clamp(y1, 0, int32_t(pase_alto));
  if (x1 <= x0 || y1 <= y0) {
    return 2;
  }
  tijera = DkScissor{uint32_t(x0), uint32_t(y0), uint32_t(x1 - x0), uint32_t(y1 - y0)};
  return 0;
}

// ---- Render targets of a draw. Nothing to close or open: binding others is all a pass change costs.

bool RenderDk::EmpezarPase(const uint64_t claves[5], uint32_t pitch) {
  EmitirCieloPendiente();  // the deferred sky belongs to the pass that ends here
  std::array<ImagenDk*, 5> imagenes{};
  for (uint32_t i = 0; i < 4; ++i) {
    if (claves[i]) {
      imagenes[i] = DestinoColor(uint32_t(claves[i] >> 24) & 0xFFF, uint32_t(claves[i] >> 16) & 0xF, pitch);
      if (!imagenes[i]) {
        return Rechazar(40, "no hay destino de color");
      }
    }
  }
  if (claves[4]) {
    imagenes[4] = DestinoProfundidad(uint32_t(claves[4] >> 24) & 0xFFF, uint32_t(claves[4] >> 16) & 0x1, pitch);
    if (!imagenes[4]) {
      return Rechazar(41, "no hay destino de profundidad");
    }
  }
  // A target whose content a resolve without copy gave away gets it back before it is drawn on (the shadow map's car
  // pass, while the shadow minimum applies, gets a pending clear instead).
  for (ImagenDk* imagen : imagenes) {
    if (imagen) {
      AntesDeCambiarDestino(imagen);  // the front buffer still painted from it gets its copy first
      RestaurarContenido(*imagen, false);
    }
  }
  AntesDe3D();
  // Creating a target records its first clear and forgets the emitted state: the binding comes after.
  uint32_t ancho = UINT32_MAX, alto = UINT32_MAX;
  DkImageView vistas[4];
  const DkImageView* colores[4] = {};
  uint32_t n = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    if (imagenes[i]) {
      dkImageViewDefaults(&vistas[n], &imagenes[i]->imagen);
      colores[n] = &vistas[n];
      ++n;
      ancho = std::min(ancho, imagenes[i]->ancho);
      alto = std::min(alto, imagenes[i]->alto);
    }
  }
  DkImageView vista_z;
  if (imagenes[4]) {
    dkImageViewDefaults(&vista_z, &imagenes[4]->imagen);
    ancho = std::min(ancho, imagenes[4]->ancho);
    alto = std::min(alto, imagenes[4]->alto);
  }
  const uint32_t categoria = CategoriaDeDestino(pitch, claves);  // GPU time by pass type (the C2 report)
  categoria_pase_ = categoria;
  const bool borrar_z = imagenes[4] && imagenes[4]->borrado_pendiente;
  MarcarGpu(borrar_z ? kGpuBorrados : categoria);
  DkCmdBuf cmd = nucleo_.comandos();
  dkCmdBufBindRenderTargets(cmd, colores, n, imagenes[4] ? &vista_z : nullptr);
  // The clears the game asked for when it resolved, done now that the targets are bound (nfsmw_dk_borrado_z_aplazado,
  // nfsmw_dk_borrado_color_aplazado): the depth's ZCULL data starts the pass valid. Only the useful area.
  bool borrado = false;
  for (uint32_t i = 0, indice = 0; i < 4; ++i) {
    if (imagenes[i]) {
      if (imagenes[i]->borrado_pendiente) {
        if (REXCVAR_GET(t3dotm_debug_probes) && fotograma_ != 0 && (fotograma_ % 120) == 0) {
          REXLOG_INFO("T3DOTM frame {} pass-begin clear-color: base {:03X} fmt {} index {}", fotograma_,
                      uint32_t((claves[i] >> 24) & 0xFFF), uint32_t((claves[i] >> 16) & 0xF), i);
        }
        if (!borrado && !borrar_z) {
          MarcarGpu(kGpuBorrados);
        }
        imagenes[i]->borrado_pendiente = false;
        BorrarFilas(*imagenes[i], indice, 0, AltoDeBorrado(*imagenes[i]));
        borrado = true;
      }
      ++indice;
    }
  }
  if (borrar_z) {
    ImagenDk& z = *imagenes[4];
    static uint32_t n_avisos = 0;
    if (n_avisos < 40) {
      ++n_avisos;
      REXLOG_INFO("T3DOTM frame {} depth-clear apply: base {:03X} fmt {} z {:.6f} stencil {:02X}", fotograma_,
                  uint32_t((claves[4] >> 24) & 0xFFF), uint32_t((claves[4] >> 16) & 0x1), z.borrado_z,
                  z.borrado_estencil);
    }
    z.borrado_pendiente = false;
    BorrarFilas(z, 0, 0, AltoDeBorrado(z));
    borrado = true;
  }
  if (imagenes[4] && REXCVAR_GET(nfsmw_dk_diag_clear_menu_depth_each_frame) &&
      (((claves[4] >> 24) & 0xFFFu) == 0u) && (((claves[4] >> 16) & 0x1u) == 1u) && pitch == 1280u &&
      fotograma_ != 0 && fotograma_ != ultimo_borrado_menu_z_) {
    ImagenDk& z = *imagenes[4];
    ultimo_borrado_menu_z_ = fotograma_;
    z.borrado_z = 0.0f;
    z.borrado_estencil = 0;
    BorrarFilas(z, 0, 0, AltoDeBorrado(z));
    borrado = true;
  }
  if (borrado) {
    MarcarGpu(categoria);
    g_.valido = false;  // the scissor is the clear's: this draw emits all of its state again
  }
  imagenes_pase_ = imagenes;
  // A new pass for the deferred sky's "first draw of the pass" only when the targets change, not when the same ones
  // are bound again after a copy.
  if (borrar_z || std::memcmp(claves_pase_previo_, claves, sizeof(claves_pase_previo_)) != 0) {
    std::copy(claves, claves + 5, claves_pase_previo_);
    dibujos_en_pase_ = 0;
  }
  // nfsmw_nativo_sombra_minimo: if this is the car pass of the shadow map, its draws are checked.
  const bool solo_profundidad = pitch >= kLadoSombrasDibujos && claves[4] && !claves[0] && !claves[1] && !claves[2] &&
                                !claves[3];
  pase_coches_sombra_ = imagenes[4] && PaseDeCochesSombra(imagenes[4], solo_profundidad);
  std::copy(claves, claves + 5, g_.pase);
  g_.pase_valido = true;
  g_.pase_ancho = ancho;
  g_.pase_alto = alto;
  ++serie_imagenes_;  // a new pass: the framing cache keys on it
  g_.pase_serie = serie_imagenes_;
  pase_escala_ = 1.0f;
  return true;
}

// ---- The deferred sky

void RenderDk::EmitirCieloPendiente() {
  if (!cielo_pendiente_) {
    return;
  }
  cielo_pendiente_ = false;
  ++cielo_emitidos_;
  const CieloDk& c = cielo_;
  const Grabado& e = c.estado;
  DkCmdBuf cmd = nucleo_.comandos();
  // Everything it would have emitted in its own place, from what it left in g_; then nothing tracked holds.
  const DkShader* shaders[2] = {e.vs, e.ps};
  dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, shaders, 2);
  dkCmdBufBindRasterizerState(cmd, &e.raster);
  dkCmdBufBindColorState(cmd, &e.color);
  dkCmdBufBindColorWriteState(cmd, &e.mascaras);
  for (uint32_t i = 0; i < 4; ++i) {
    if ((e.color.blendEnableMask >> i) & 0x1) {
      dkCmdBufBindBlendState(cmd, i, &e.mezclas[i]);
    }
  }
  dkCmdBufBindDepthStencilState(cmd, &e.profundidad);
  if (e.profundidad.stencilTestEnable) {
    dkCmdBufSetStencil(cmd, DkFace_Front, uint8_t(e.stencil[0] >> 16), uint8_t(e.stencil[0]), uint8_t(e.stencil[0] >> 8));
    dkCmdBufSetStencil(cmd, DkFace_Back, uint8_t(e.stencil[1] >> 16), uint8_t(e.stencil[1]), uint8_t(e.stencil[1] >> 8));
  }
  dkCmdBufSetBlendConst(cmd, e.mezcla_constante[0], e.mezcla_constante[1], e.mezcla_constante[2],
                        e.mezcla_constante[3]);
  if (e.raster.depthBiasEnableMask) {
    dkCmdBufSetDepthBias(cmd, e.sesgo[0], 0.0f, e.sesgo[1]);
  }
  dkCmdBufSetPrimitiveRestart(cmd, e.reinicio, 0xFFFFFFFFu);
  const DkViewport v = {e.viewport[0], e.viewport[1], e.viewport[2], e.viewport[3], e.viewport[4], e.viewport[5]};
  dkCmdBufSetViewports(cmd, 0, &v, 1);
  const DkViewportSwizzle sw = {DkSwizzle_PositiveX, e.volteado ? DkSwizzle_NegativeY : DkSwizzle_PositiveY,
                                DkSwizzle_PositiveZ, DkSwizzle_PositiveW};
  dkCmdBufSetViewportSwizzles(cmd, 0, &sw, 1);
  dkCmdBufSetScissors(cmd, 0, &e.tijera, 1);
  dkCmdBufBindVtxAttribState(cmd, e.entrada->atributos.data(), e.entrada->n_atributos);
  dkCmdBufBindVtxBufferState(cmd, e.entrada->estado_bufers.data(), uint32_t(e.entrada->enlaces.size()));
  if (e.n_texturas) {
    dkCmdBufBindTextures(cmd, DkStage_Fragment, 0, e.texturas.data(), e.n_texturas);
  }
  dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 0, e.ubo[0], kUboBytesVs);
  dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 1, e.ubo[1], kUboBytesPs);
  dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 2, e.ubo[2], kUboBytesCompartidas);
  dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 2, e.ubo[2], kUboBytesCompartidas);
  for (uint32_t b = 0; b < c.n_bufers; ++b) {
    dkCmdBufBindVtxBuffers(cmd, b, &c.bufers[b], 1);  // one per call (deko3d 0.5.0, see Dibujar)
  }
  if (c.con_indices) {
    dkCmdBufBindIdxBuffer(cmd, c.indices_de_16 ? DkIdxFormat_Uint16 : DkIdxFormat_Uint32, c.indices);
    dkCmdBufDrawIndexed(cmd, c.primitiva, c.n_indices, 1, 0, -int32_t(c.vmin), 0);
  } else {
    dkCmdBufDraw(cmd, c.primitiva, c.cuenta, 1, 0, 0);
  }
  ++dibujos_en_pase_;
  // The next draw emits all of its own state again; the pass stays bound. What it compares without g_.valido (the
  // shaders and the uniform buffers) is what the sky left bound.
  g_.valido = false;
  g_.vs = e.vs;
  g_.ps = e.ps;
  std::copy(std::begin(e.ubo), std::end(e.ubo), std::begin(g_.ubo));
}

// Once per frame (Presentar): the guard counts the frames in which the dome appears.
void RenderDk::CerrarFotogramaDeLaGuardiaDelCielo() {
  const uint32_t en_este = cielo_guardia_en_fotograma_;
  cielo_guardia_en_fotograma_ = 0;
  if (cielo_guardia_ != kCieloMirando || en_este == 0) {
    return;  // a frame without the dome (menus, loading) says nothing
  }
  cielo_guardia_max_ = std::max(cielo_guardia_max_, en_este);
  if (en_este == 1) {
    ++cielo_guardia_con_uno_;
  }
  if (++cielo_guardia_fotogramas_ < kCieloFotogramasPrueba) {
    return;
  }
  if (cielo_guardia_max_ == 1 && cielo_guardia_con_uno_ >= kCieloFotogramasPrueba) {
    cielo_guardia_ = kCieloAplazando;
    REXLOG_INFO("[deko3d] cielo: guardia SUPERADA ({} fotogramas con exactamente un domo, nunca dos); se aplaza el "
                "cielo de la escena a partir de ahora",
                cielo_guardia_con_uno_);
  } else {
    cielo_guardia_ = kCieloDescartado;
    REXLOG_WARN("[deko3d] cielo: guardia NO superada (maximo {} domos en un fotograma, {} de {} con uno); no se "
                "aplaza nada",
                cielo_guardia_max_, cielo_guardia_con_uno_, cielo_guardia_fotogramas_);
  }
}

// ---- Shaders

RenderDk::InfoShader& RenderDk::InfoDe(const EntradaShader& entrada) {
  InfoShader& info = info_shaders_[&entrada];
  if (!info.huella) {
    const auto& espirv = entrada.spirv;
    info.huella = deko::HuellaSpirv(espirv);
    info.mascara = deko::MascaraEspecializacion(espirv);
  }
  if (!entrada.vertices && !info.interpoladores_listos) {
    // What the pixel shader reads: the vertex shader variant (the PC tool does the same, nfsmw_dksh.cpp).
    info.interpoladores = deko::SpirvAGlsl(entrada.spirv, 0).interpoladores;
    info.interpoladores_listos = true;
  }
  return info;
}

const DkShader* RenderDk::ShaderDe(const EntradaShader& entrada, uint32_t especializacion, uint32_t salidas,
                                   uint32_t variante_ps) {
  InfoShader& info = InfoDe(entrada);
  // The SPIR-V: the library's, or the bright pass replaced by a glow variant (same inputs and constants, so the
  // library shader's mask applies).
  std::span<const uint32_t> espirv(entrada.spirv);
  if (variante_ps) {
    const std::span<const uint32_t> v = hooks_.SpirvDeVariante(variante_ps);
    if (!v.empty()) {
      espirv = v;
    }
  }
  const uint32_t espec = especializacion & info.mascara;
  const uint32_t variante = entrada.vertices ? salidas : variante_ps;
  const ClaveCargado clave{&entrada, espec, variante};
  if (const auto it = cargados_.find(clave); it != cargados_.end()) {
    return it->second.get();
  }
  const deko::CacheDksh::Clave clave_cache{info.huella, espec, variante};
  char nombre[64];
  std::snprintf(nombre, sizeof(nombre), "%s n%u %08X %08X", entrada.vertices ? "VS" : "PS", entrada.numero, espec,
                variante);
  auto cargar = [&](const std::vector<uint8_t>& dksh) -> const DkShader* {
    auto shader = std::make_unique<DkShader>();
    if (!nucleo_.CargarShader(*shader, dksh, nombre)) {
      shader.reset();
    }
    const DkShader* puntero = shader.get();
    if (puntero) {
      // For the GPU profile: uam's DkshHeader (code_sz at 12, programs_off at 16) and the program header's num_gprs
      // (at 8) and per_warp_scratch_sz (at 20).
      DatosShaderDk datos{info.huella, entrada.numero, espec, variante, entrada.vertices};
      uint32_t cabecera[6] = {};
      if (dksh.size() >= sizeof(cabecera)) {
        std::memcpy(cabecera, dksh.data(), sizeof(cabecera));
        datos.bytes_codigo = cabecera[3];
        uint32_t programa[6] = {};
        if (uint64_t(cabecera[4]) + sizeof(programa) <= dksh.size()) {
          std::memcpy(programa, dksh.data() + cabecera[4], sizeof(programa));
          datos.registros = programa[2];
          datos.scratch = programa[5];
        }
      }
      datos_shaders_[puntero] = datos;
    }
    cargados_.emplace(clave, std::move(shader));
    return puntero;
  };
  if (const std::vector<uint8_t>* dksh = cache_.Buscar(clave_cache)) {
    ++aciertos_cache_;
    return cargar(*dksh);
  }
  static const bool en_fondo = REXCVAR_GET(nfsmw_dk_compilar_en_fondo);
  if (entrada.vertices && variante != kTodasLasSalidas && en_fondo &&
      cache_.Buscar({info.huella, espec, kTodasLasSalidas})) {
    // The variant with every interpolator draws the same (the pixel shader ignores the rest) while the exact one
    // compiles on the worker; it is not remembered here, so the next draw looks in the cache again.
    const uint64_t h = XXH3_64bits(&clave_cache, sizeof(clave_cache));
    if (en_fondo_.emplace(h, true).second) {
      const deko::GlslDeko g = deko::SpirvAGlsl(entrada.spirv, espec, variante);
      if (!g.glsl.empty()) {
        std::weak_ptr<Bandeja> bandeja = bandeja_;
        compilador_.Encolar(true, g.glsl, [bandeja, clave_cache](deko::Compilador::Resultado r) {
          if (const auto b = bandeja.lock()) {
            std::lock_guard<std::mutex> cerrojo(b->candado);
            if (r.ok) {
              b->hechas.emplace_back(clave_cache, std::move(r.dksh));
            } else {
              ++b->fallidas;
            }
          }
        });
      }
    }
    return ShaderDe(entrada, especializacion, kTodasLasSalidas);
  }
  if (!entrada.vertices && variante_ps && en_fondo) {
    // A pixel shader variant draws as the library's shader while it compiles on the worker: the same image (early
    // depth only changes speed) or, for the glow, the game's own bright pass for a few frames.
    const uint64_t h = XXH3_64bits(&clave_cache, sizeof(clave_cache));
    if (en_fondo_.emplace(h, true).second) {
      deko::GlslDeko g = deko::SpirvAGlsl(espirv, espec, kTodasLasSalidas);
      if (!g.glsl.empty()) {
        if (variante_ps & kVarianteZTemprana) {
          DeclararZTemprana(g.glsl);
        }
        std::weak_ptr<Bandeja> bandeja = bandeja_;
        compilador_.Encolar(false, g.glsl, [bandeja, clave_cache](deko::Compilador::Resultado r) {
          if (const auto b = bandeja.lock()) {
            std::lock_guard<std::mutex> cerrojo(b->candado);
            if (r.ok) {
              b->hechas.emplace_back(clave_cache, std::move(r.dksh));
            } else {
              ++b->fallidas;
            }
          }
        });
      }
    }
    return ShaderDe(entrada, especializacion, salidas, 0);
  }
  // On the spot (it blocks the ring thread for one compile: ~40-100 ms on the console).
  const uint64_t inicio = deko::AhoraNs();
  deko::GlslDeko g = deko::SpirvAGlsl(espirv, espec, entrada.vertices ? variante : kTodasLasSalidas);
  if (g.glsl.empty()) {
    REXLOG_ERROR("[deko3d] {}: no se pudo pasar a GLSL: {}", nombre, g.error);
    cargados_.emplace(clave, nullptr);
    return nullptr;
  }
  if (!entrada.vertices && (variante_ps & kVarianteZTemprana)) {
    DeclararZTemprana(g.glsl);
  }
  const deko::Compilador::Resultado r = compilador_.Compilar(entrada.vertices, g.glsl);
  if (!r.ok) {
    REXLOG_ERROR("[deko3d] {}: uam no lo compila: {}", nombre, r.log);
    cargados_.emplace(clave, nullptr);
    return nullptr;
  }
  ++compilados_en_el_acto_;
  if (compilados_en_el_acto_ <= 64) {
    REXLOG_INFO("[deko3d] {} compilado en el acto en {:.1f} ms ({} bytes de DKSH)", nombre,
                double(deko::AhoraNs() - inicio) / 1e6, r.dksh.size());
  }
  cache_.Anadir(clave_cache, r.dksh);
  cache_sucia_ = true;
  return cargar(r.dksh);
}

void RenderDk::RecogerCompilaciones() {
  std::vector<std::pair<deko::CacheDksh::Clave, std::vector<uint8_t>>> hechas;
  uint32_t fallidas = 0;
  {
    std::lock_guard<std::mutex> cerrojo(bandeja_->candado);
    hechas.swap(bandeja_->hechas);
    fallidas = bandeja_->fallidas;
    bandeja_->fallidas = 0;
  }
  for (auto& [clave, dksh] : hechas) {
    cache_.Anadir(clave, std::move(dksh));
    ++compilados_en_fondo_;
    cache_sucia_ = true;
  }
  if (fallidas) {
    REXLOG_WARN("[deko3d] {} compilaciones en segundo plano fallidas (se sigue con la variante completa)", fallidas);
  }
}

// ---- The draw

bool RenderDk::Dibujar(const PeticionDibujo& p) {
  const uint32_t* r = p.registros;
  if (!r || !p.vs || p.vs->spirv.empty()) {
    return false;
  }
  const uint64_t inicio_ns = deko::AhoraNs();
  const uint64_t espera_inicio_ns = nucleo_.NsEsperandoValla();  // waits for the GPU are not recording time
  // Stage times (ns_etapas_), without the waits for the GPU that may happen inside a stage.
  uint64_t marca_etapa = inicio_ns, espera_etapa = espera_inicio_ns;
  auto cortar_etapa = [&](uint32_t etapa) {
    const uint64_t ahora = deko::AhoraNs(), espera = nucleo_.NsEsperandoValla();
    ns_etapas_[etapa] += (ahora - marca_etapa) - (espera - espera_etapa);
    marca_etapa = ahora;
    espera_etapa = espera;
  };
  // A guest wait for the GPU: the game may rewrite vertex memory it already drew from (DedupeVertices).
  if (const uint32_t sinc = g_sincronizaciones_anillo.load(std::memory_order_relaxed); sinc != dedupe_sinc_vista_) {
    dedupe_sinc_vista_ = sinc;
    dedupe_.Olvidar();
    geometria_.Olvidar();
  }
  // --- Primitive
  const uint32_t modo_edram = r[gr::XE_GPU_REG_RB_MODECONTROL] & 0x7;
  if (modo_edram != uint32_t(xenos::EdramMode::kColorDepth) && modo_edram != 5) {
    return Rechazar(1, "modo EDRAM sin color ni profundidad");
  }
  if (!oclusion_activa_.valida && REXCVAR_GET(nfsmw_dk_diag_skip_prepass) &&
      (!p.vs || p.vs->huella != 0x1E6883FCCDE1F688ull)) {
    const uint32_t pitch_prepass = r[gr::XE_GPU_REG_RB_SURFACE_INFO] & 0x3FFF;
    const uint32_t tipo_prepass = r[gr::XE_GPU_REG_VGT_DRAW_INITIATOR] & 0x3F;
    // v231: the 3D5 prepass is a RectangleList (type 8), so v225's type != 8 guard
    // never skipped it.  Skip the depth-only 3D5/lighting prepasses explicitly.
    if (pitch_prepass == 1040 && tipo_prepass != 8) {
      if (modo_edram == 5) {
        return true;  // scene depth-only prepass: the base pass writes its own depth
      }
      if (modo_edram == uint32_t(xenos::EdramMode::kColorDepth) &&
          (r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xFFFFu) == 0) {
        return true;  // masked (alpha-tested) prepass: all color masks off
      }
    }
  }
  // Mode 5 (depth only): the Xenos does not run the pixel shader.
  const EntradaShader* ps = modo_edram == uint32_t(xenos::EdramMode::kColorDepth) ? p.ps : nullptr;
  if (!ps && modo_edram == uint32_t(xenos::EdramMode::kColorDepth)) {
    return false;
  }
  if (ps && ps->spirv.empty()) {
    return false;
  }
  if (ps && ps->huella == 0x55D770DA1704CC4Eull) {
    // v228: sample S0 while it is still the 520x296 RGBA8 resolve of EDRAM base 45A.
    // Waiting until the end-of-frame probe is too late: the same 18F40000 address is
    // then already recreated as a 264x148 RGBA16F target.
    static uint64_t v228_ultimo_s0_probe = 0;
    if (REXCVAR_GET(t3dotm_debug_probes) && fotograma_ != 0 && (fotograma_ % 120) == 0 &&
        v228_ultimo_s0_probe != fotograma_) {
      const uint32_t* fetch0 = r + kRegFetch;
      const uint32_t dir_s0 = ((fetch0[1] >> 12) << 12) & 0x1FFFFFFFu;
      if (const ImagenDk* s0 = TexturaResuelta(dir_s0)) {
        v228_ultimo_s0_probe = fotograma_;
        auto cmd_s0 = nucleo_.comandos();
        dkCmdBufBarrier(cmd_s0, DkBarrier_Full, DkInvalidateFlags_Image);
        probe_.Record(nucleo_, "R18F4S0", s0->imagen, s0->formato, 0, 0, s0->ancho, s0->alto);
        dkCmdBufBarrier(cmd_s0, DkBarrier_Full, DkInvalidateFlags_Image);
        REXLOG_INFO("[v228] PS 55D770 S0 probe: dir {:08X} {}x{} fmt {}", dir_s0, s0->ancho, s0->alto,
                    uint32_t(s0->formato));
        // v229: the three FrameProbe patches can all land in the black right half.  Keep the
        // complete 520x296 S0 image in a dedicated readback block for an aligned full-frame PPM.
        if (s0->formato == DkImageFormat_RGBA8_Unorm) {
          const uint32_t bpp_s0 = 4u;
          const uint32_t bytes_s0 = s0->ancho * s0->alto * bpp_s0;
          if (probe_s0_cap_ < bytes_s0) {
            probe_s0_full_ = nucleo_.CrearBloqueLectura(bytes_s0, "T3DOTM S0 full probe");
            probe_s0_cap_ = probe_s0_full_ ? bytes_s0 : 0;
          }
          if (probe_s0_full_) {
            DkImageView view_s0;
            dkImageViewDefaults(&view_s0, &s0->imagen);
            const DkImageRect rect_s0{0, 0, 0, s0->ancho, s0->alto, 1};
            const DkCopyBuf out_s0{dkMemBlockGetGpuAddr(probe_s0_full_), s0->ancho * bpp_s0, bytes_s0};
            auto cmd_full = nucleo_.comandos();
            dkCmdBufBarrier(cmd_full, DkBarrier_Full, DkInvalidateFlags_Image);
            dkCmdBufCopyImageToBuffer(cmd_full, &view_s0, &rect_s0, &out_s0, 0);
            dkCmdBufBarrier(cmd_full, DkBarrier_Full, DkInvalidateFlags_Image);
            probe_s0_w_ = s0->ancho;
            probe_s0_h_ = s0->alto;
            probe_s0_frame_ = fotograma_;
            probe_s0_pendiente_ = true;
          }
        }
      }
    }
    static uint32_t v224_logs = 0;
    if (v224_logs < 4) {
      ++v224_logs;
      REXLOG_INFO("[v224] PS 55D770 draw: VS {:016X} samplers {}", p.vs->huella, ps->samplers.size());
      for (const SamplerShader& sampler : ps->samplers) {
        const uint32_t* fetch = r + kRegFetch + uint32_t(sampler.registro) * 6;
        REXLOG_INFO("[v224] PS 55D770 S{} reg {} fetch {:08X} {:08X} {:08X} {:08X} {:08X} {:08X} dim {} fmt {}",
                    sampler.registro, sampler.registro, fetch[0], fetch[1], fetch[2], fetch[3], fetch[4], fetch[5],
                    (fetch[5] >> 9) & 0x3, fetch[1] & 0x3F);
      }
    }
    if (REXCVAR_GET(nfsmw_dk_diag_skip_ps55d770)) {
      return true;
    }
  }
  if (ps && ps->huella == 0x52929C43BD38C3ABull && REXCVAR_GET(nfsmw_dk_diag_skip_ps52929) &&
      ((r[gr::XE_GPU_REG_RB_COLOR_INFO] & 0xFFFu) == 0x2D0u)) {
    return true;
  }
  if (ps && ps->huella == 0xF6AFAEAD7D170F51ull) {
    static uint32_t v241_logs = 0;
    if (v241_logs < 8) {
      ++v241_logs;
      REXLOG_INFO("[v241] menu PS F6AF draw: VS {:016X} samplers {}", p.vs->huella, ps->samplers.size());
      for (const SamplerShader& sampler : ps->samplers) {
        const uint32_t* fetch = r + kRegFetch + uint32_t(sampler.registro) * 6;
        const uint32_t base = ((fetch[1] >> 12) << 12) & 0x1FFFFFFFu;
        REXLOG_INFO("[v241] menu PS F6AF S{} fetch {:08X} {:08X} {:08X} {:08X} {:08X} {:08X} base {:08X} dim {} fmt {}",
                    sampler.registro, fetch[0], fetch[1], fetch[2], fetch[3], fetch[4], fetch[5], base,
                    (fetch[5] >> 9) & 0x3, fetch[1] & 0x3F);
      }
    }
  }
  if (REXCVAR_GET(nfsmw_dk_diag_invalidate_textures_each_frame)) {
    static uint64_t v239_ultimo_frame_cache = 0;
    if (v239_ultimo_frame_cache != fotograma_) {
      v239_ultimo_frame_cache = fotograma_;
      ++generacion_texturas_;
    }
  }
  if (ps && (ps->huella == 0x6D587825F2C1B05Cull || ps->huella == 0x9F393D6C968E3A51ull)) {
    static uint32_t v230_logs = 0;
    if (v230_logs < 12) {
      ++v230_logs;
      REXLOG_INFO("[v230] 45A PS {:016X} draw: VS {:016X} samplers {}", ps->huella, p.vs->huella,
                  ps->samplers.size());
      for (const SamplerShader& sampler : ps->samplers) {
        const uint32_t* fetch = r + kRegFetch + uint32_t(sampler.registro) * 6;
        const uint32_t base = ((fetch[1] >> 12) << 12) & 0x1FFFFFFFu;
        REXLOG_INFO("[v230] 45A PS {:016X} S{} fetch {:08X} {:08X} {:08X} {:08X} {:08X} {:08X} base {:08X} dim {} fmt {}",
                    ps->huella, sampler.registro, fetch[0], fetch[1], fetch[2], fetch[3], fetch[4], fetch[5], base,
                    (fetch[5] >> 9) & 0x3, fetch[1] & 0x3F);
      }
    }
  }
  const uint32_t iniciador = r[gr::XE_GPU_REG_VGT_DRAW_INITIATOR];
  const uint32_t tipo = iniciador & 0x3F;
  const uint32_t fuente = (iniciador >> 6) & 0x3;
  const bool indices32 = (iniciador >> 11) & 0x1;
  uint32_t cuenta = iniciador >> 16;
  if (!cuenta) {
    return true;
  }
  DkPrimitive primitiva;
  bool admite_reinicio = false;
  switch (tipo) {
    case 1:
      primitiva = DkPrimitive_Points;
      break;
    case 2:
      primitiva = DkPrimitive_Lines;
      break;
    case 3:
      primitiva = DkPrimitive_LineStrip;
      admite_reinicio = true;
      break;
    case 4:
      primitiva = DkPrimitive_Triangles;
      break;
    case 5:
      primitiva = DkPrimitive_TriangleFan;
      admite_reinicio = true;
      break;
    case 6:
      primitiva = DkPrimitive_TriangleStrip;
      admite_reinicio = true;
      break;
    case 8:
      // RectangleList: expanded to two triangles per rectangle below (the three guest corners become six vertices).
      primitiva = DkPrimitive_Triangles;
      break;
    case 13:
      primitiva = DkPrimitive_Quads;  // native (the Vulkan backend makes triangle lists of them)
      break;
    default:
      return Rechazar(100 + tipo, "tipo de primitiva todavia no soportado");
  }
  if (fuente == uint32_t(xenos::SourceSelect::kImmediate)) {
    return Rechazar(2, "indices inmediatos");
  }
  const bool sin_recorte = (r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL] >> 16) & 0x1;
  const uint32_t modo_sc = r[gr::XE_GPU_REG_PA_SU_SC_MODE_CNTL];
  if (((modo_sc >> 3) & 0x3) == 2 && ((modo_sc >> 5) & 0x7) != 2) {
    return Rechazar(4, "poligonos dibujados como puntos o lineas");
  }
  const EntradaVerticesDk* entrada = EntradaDe(p);
  if (!entrada) {
    return false;
  }

  // --- Render targets and what can be skipped
  uint32_t pitch = r[gr::XE_GPU_REG_RB_SURFACE_INFO] & 0x3FFF;
  const uint32_t msaa_surface = (r[gr::XE_GPU_REG_RB_SURFACE_INFO] >> 16) & 0x3;
  const uint32_t mascara_registro =
      modo_edram == uint32_t(xenos::EdramMode::kColorDepth) ? r[gr::XE_GPU_REG_RB_COLOR_MASK] : 0;
  static constexpr uint32_t kInfoColor[4] = {gr::XE_GPU_REG_RB_COLOR_INFO, gr::XE_GPU_REG_RB_COLOR1_INFO,
                                             gr::XE_GPU_REG_RB_COLOR2_INFO, gr::XE_GPU_REG_RB_COLOR3_INFO};
  static constexpr uint32_t kMezcla[4] = {gr::XE_GPU_REG_RB_BLENDCONTROL0, gr::XE_GPU_REG_RB_BLENDCONTROL1,
                                          gr::XE_GPU_REG_RB_BLENDCONTROL2, gr::XE_GPU_REG_RB_BLENDCONTROL3};
  uint64_t claves[5] = {};
  uint32_t mascaras = 0;
  bool hay_destino = false;
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t mascara = (mascara_registro >> (i * 4)) & 0xF;
    if (!mascara || !ps || !((ps->salidas >> i) & 0x1)) {
      continue;
    }
    const uint32_t info = r[kInfoColor[i]];
    const uint32_t formato = CanonizarFormatoDestinoColor((info >> 16) & 0xF);
    if (FormatoHostDestinoColor(formato) == DkImageFormat_None) {
      return Rechazar(200 + formato, "formato de destino de color todavia no soportado");
    }
    claves[i] = (uint64_t(1) << 63) | (uint64_t(info & 0xFFF) << 24) | (uint64_t(formato) << 16) | pitch;
    mascaras |= mascara << (i * 4);
    hay_destino = true;
  }
  const uint32_t control_profundidad = r[gr::XE_GPU_REG_RB_DEPTHCONTROL];
  // Draws that cannot change a pixel (nfsmw_nativo_saltar_invisibles; the Vulkan backend explains both cases).
  static const bool saltar_invisibles = REXCVAR_GET(nfsmw_nativo_saltar_invisibles);
  if (saltar_invisibles && mascaras) {
    const uint32_t control_color = r[gr::XE_GPU_REG_RB_COLORCONTROL];
    const bool alfa_nunca = ((control_color >> 3) & 0x1) && (control_color & 0x7) == 0;
    uint32_t mascaras_utiles = 0;
    for (uint32_t i = 0; i < 4; ++i) {
      const uint32_t mascara_i = (mascaras >> (i * 4)) & 0xF;
      if (!mascara_i) {
        continue;
      }
      const uint32_t m = r[kMezcla[i]] & 0x1FFF1FFF;
      const bool copia_color = (m & 0x1F) == 0 && ((m >> 8) & 0x1F) == 1 && ((m >> 5) & 0x7) == 0;
      const bool copia_alfa = ((m >> 16) & 0x1F) == 0 && ((m >> 24) & 0x1F) == 1 && ((m >> 21) & 0x7) == 0;
      if (((mascara_i & 0x7) != 0 && !copia_color) || ((mascara_i & 0x8) != 0 && !copia_alfa)) {
        mascaras_utiles |= mascara_i << (i * 4);
      }
    }
    if (!mascaras_utiles || alfa_nunca) {
      const bool deja_rastro =
          !alfa_nunca && ((((control_profundidad >> 1) & 0x1) && ((control_profundidad >> 2) & 0x1)) ||
                          (control_profundidad & 0x1));
      if (!deja_rastro) {
        return true;
      }
    }
  }
  // No color to write: the pixel shader only matters if it can discard or writes depth.
  if (!mascaras && ps) {
    const uint32_t control_color = r[gr::XE_GPU_REG_RB_COLORCONTROL];
    const bool prueba_alfa = ((control_color >> 3) & 0x1) && (control_color & 0x7) != 7;
    static const bool sin_ps_sin_color = REXCVAR_GET(nfsmw_nativo_sin_ps_sin_color);
    if (!prueba_alfa && !ps->descarta && !(ps->salidas & 0x10)) {
      if (sin_ps_sin_color) {
        ps = nullptr;
      }
    } else if (REXCVAR_GET(nfsmw_sombras_sin_vegetacion) && REXCVAR_GET(nfsmw_nativo_ps_solo_alfa)) {
      // Only the alpha test is left (vegetation in the shadow map): not drawn (nfsmw_sombras_sin_vegetacion).
      return true;
    }
  }
  float escala_pase_dibujo = 1.0f;
  ImagenDk* color_alias_fast_clear = nullptr;
  uint32_t color_alias_fmt_guest = 0;
  bool ignorar_color_alias_no_creado = false;
  if (control_profundidad & 0x3) {  // stencil or z
    const uint32_t info = r[gr::XE_GPU_REG_RB_DEPTH_INFO];
    const uint32_t base_z = info & 0xFFF;
    const uint32_t fmt_z = (info >> 16) & 0x1;
    const bool medio_ancho_conocido =
        (base_z == 0x000 && fmt_z == 1 && (pitch == 520 || pitch == 640)) ||
        (base_z == 0x3D5 && fmt_z == 1 && pitch == 280) ||
        (base_z == 0x1E1 && fmt_z == 0 && (pitch == 400 || pitch == 280)) ||
        (base_z == 0x45A && fmt_z == 0 && pitch == 280) ||
        (base_z == 0x2D0 && fmt_z == 0 && pitch == 640) ||
        (base_z == 0x3C2 && fmt_z == 0 && pitch == 520) ||
        (base_z == 0x3D5 && fmt_z == 0 && pitch == 520);
    const bool fast_clear_half_pitch =
        p.vs && p.vs->huella == 0x1E6883FCCDE1F688ull && !mascaras && pitch > 0 &&
        (msaa_surface == 2 || medio_ancho_conocido);
    if (fast_clear_half_pitch) {
      const uint32_t full_pitch = pitch * 2;
      // When fmt_z == 0 and RB_DEPTHCONTROL == 0x00008777 (writing both Z24 and Stencil8), UE3 is using Xenos 4xMSAA
      // depth fast-clear to clear a 32bpp color render target at the same EDRAM base (e.g. 45Af0@560 cleared to
      // 0xFFFFFFFF white, 2D0f0@1280 / 3C2f3@1040 / 3D5f2@1040 / 1E1f0@560 cleared to 0).
      if (fmt_z == 0 && control_profundidad == 0x00008777u) {
        for (auto& [k_col, img_col] : destinos_) {
          const uint32_t b_col = uint32_t((k_col >> 20) & 0xFFF);
          const uint32_t f_col = uint32_t((k_col >> 16) & 0xF);
          const uint32_t p_col = uint32_t(k_col & 0xFFFF);
          if (b_col == base_z && p_col == full_pitch &&
              !xenos::IsColorRenderTargetFormat64bpp(xenos::ColorRenderTargetFormat(f_col))) {
            color_alias_fast_clear = &img_col;
            color_alias_fmt_guest = f_col;
            break;
          }
        }
        if (!color_alias_fast_clear && (base_z == 0x45A || base_z == 0x1E1) && full_pitch == 560) {
          color_alias_fast_clear = DestinoColor(base_z, 0, full_pitch);
          color_alias_fmt_guest = 0;
        }
        if (!color_alias_fast_clear) {
          ignorar_color_alias_no_creado = true;
        }
      }
      if (!color_alias_fast_clear && !ignorar_color_alias_no_creado) {
        // True 4xMSAA half-pitch depth/stencil fast-clear (e.g. menu 000f1 640->1280 stencil clip clear, scene 000f1
        // 520->1040 clear, deferred light 3D5f1 280->560 stencil clear, shadow map 1E1f0 400->800 quadrant clear).
        pitch = full_pitch;
        escala_pase_dibujo = 2.0f;
      }
    }
    if (ignorar_color_alias_no_creado) {
      return true;
    }
    const uint64_t marca_escala = escala_pase_dibujo != 1.0f ? (uint64_t(1) << 61) : 0ull;
    claves[4] = (uint64_t(1) << 62) | marca_escala | (uint64_t(base_z) << 24) | (uint64_t(fmt_z) << 16) | pitch;
    hay_destino = true;
  }
  if (!hay_destino || !pitch) {
    return true;  // writes nothing visible
  }
  const bool destino_sombras = pitch >= 1600 && claves[4] && !claves[0] && !claves[1] && !claves[2] && !claves[3];

  // --- Depth bias (GetPreferredFacePolygonOffset and command_processor.cpp's scale, as the Vulkan backend)
  const uint32_t desplazamiento = r[gr::XE_GPU_REG_VGT_INDX_OFFSET] & 0xFFFFFF;
  const bool reinicio = admite_reinicio && ((modo_sc >> 21) & 0x1);
  float escala_sesgo = 0.0f, desplazamiento_sesgo = 0.0f;
  if (tipo >= 4) {
    if (((modo_sc >> 11) & 0x1) && !(modo_sc & 0x1)) {
      escala_sesgo = Flotante(r[gr::XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_SCALE]);
      desplazamiento_sesgo = Flotante(r[gr::XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_OFFSET]);
    }
    if (((modo_sc >> 12) & 0x1) && !((modo_sc >> 1) & 0x1) && escala_sesgo == 0.0f && desplazamiento_sesgo == 0.0f) {
      escala_sesgo = Flotante(r[gr::XE_GPU_REG_PA_SU_POLY_OFFSET_BACK_SCALE]);
      desplazamiento_sesgo = Flotante(r[gr::XE_GPU_REG_PA_SU_POLY_OFFSET_BACK_OFFSET]);
    }
  } else if ((modo_sc >> 13) & 0x1) {
    escala_sesgo = Flotante(r[gr::XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_SCALE]);
    desplazamiento_sesgo = Flotante(r[gr::XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_OFFSET]);
  }
  float sesgo[2] = {desplazamiento_sesgo * (((r[gr::XE_GPU_REG_RB_DEPTH_INFO] >> 16) & 0x1)
                                                ? float(uint32_t(1) << 24)
                                                : float((uint32_t(1) << 24) - 1)),
                    escala_sesgo * (1.0f / 16.0f)};
  if (destino_sombras && tipo >= 4 && sesgo[0] == 0.0f && sesgo[1] == 0.0f) {
    sesgo[0] = float(REXCVAR_GET(nfsmw_nativo_sombras_sesgo_constante)) * 1000.0f;
    sesgo[1] = float(REXCVAR_GET(nfsmw_nativo_sombras_sesgo_pendiente)) * 0.1f;
  }
  const bool con_sesgo = sesgo[0] != 0.0f || sesgo[1] != 0.0f;

  // --- Vertex range and indices
  uint32_t vmin = UINT32_MAX;
  uint32_t vmax = 0;
  bool con_indices = false;
  bool indices_de_16 = false;
  uint32_t n_indices = 0;
  // The indices are either in the geometry store already (indices_almacen, with their range), or converted straight
  // into the ring at the upload below, in one pass: here only their range is read (the vertex ranges and the upload
  // space depend on it, and the ring slot may still change before the upload).
  const uint8_t* indices_datos = nullptr;
  xenos::Endian indices_orden = xenos::Endian::kNone;
  uint32_t indice_reinicio = 0;
  deko::AlmacenGeometria::Resultado indices_almacen{};
  if (fuente == uint32_t(xenos::SourceSelect::kDMA)) {
    const uint32_t tamano = r[gr::XE_GPU_REG_VGT_DMA_SIZE];
    auto orden = static_cast<xenos::Endian>(tamano >> 30);
    // Normalize 32-bit swap modes on 16-bit index buffers, matching Xenia's PrimitiveProcessor (473-474).
    if (!indices32 && orden != xenos::Endian::kNone && orden != xenos::Endian::k8in16) {
      orden = orden == xenos::Endian::k8in32 ? xenos::Endian::k8in16 : xenos::Endian::kNone;
    }
    const uint32_t bytes = indices32 ? 4 : 2;
    const uint32_t base = r[gr::XE_GPU_REG_VGT_DMA_BASE] & ~(bytes - 1);
    if (cuenta > (tamano & 0xFFFFFF) || uint64_t(base & 0x1FFFFFFF) + uint64_t(cuenta) * bytes > kMemoriaFisica) {
      return Rechazar(7, "indices fuera de su bufer");
    }
    const uint8_t* datos = memoria_->TranslatePhysical(base & 0x1FFFFFFF);
    indices_datos = datos;
    indices_orden = orden;
    indice_reinicio = r[gr::XE_GPU_REG_VGT_MULTI_PRIM_IB_RESET_INDX] & 0xFFFFFF;
    // The usual case: 16 bits without restart or offset, uploaded as 16 bits. The rest as 32 bits.
    indices_de_16 = !indices32 && !reinicio && !desplazamiento &&
                    (orden == xenos::Endian::k8in16 || orden == xenos::Endian::kNone);
    const bool girar = orden == xenos::Endian::k8in16;
    if (geometria_.activo() && cuenta * bytes > 512) {
      // Everything the conversion depends on (bit 63: indices; the vertex modes are the byte order alone).
      const uint64_t modo = (uint64_t(1) << 63) | uint64_t(indices32) | (uint64_t(orden) << 1) |
                            (uint64_t(reinicio) << 3) | (uint64_t(desplazamiento) << 4) |
                            (uint64_t(reinicio ? indice_reinicio : 0) << 28);
      indices_almacen = geometria_.Buscar(
          datos, cuenta * bytes, modo, cuenta * (indices_de_16 ? 2u : 4u),
          [&](uint8_t* destino, uint32_t& minimo, uint32_t& maximo) {
            if (indices_de_16) {
              IndicesDe16<true>(datos, cuenta, reinterpret_cast<uint16_t*>(destino), girar, minimo, maximo);
            } else {
              IndicesDe32<true>(datos, cuenta, indices32, orden, reinicio, indice_reinicio, desplazamiento,
                                reinterpret_cast<uint32_t*>(destino), minimo, maximo);
            }
          });
    }
    if (indices_almacen.gpu) {
      vmin = indices_almacen.vmin;
      vmax = indices_almacen.vmax;
    } else if (indices_de_16) {
      IndicesDe16<false>(datos, cuenta, nullptr, girar, vmin, vmax);
    } else {
      IndicesDe32<false>(datos, cuenta, indices32, orden, reinicio, indice_reinicio, desplazamiento, nullptr, vmin,
                         vmax);
    }
    if (vmin > vmax) {
      return true;  // resets only
    }
    con_indices = true;
    n_indices = cuenta;
  } else {
    vmin = desplazamiento;
    vmax = desplazamiento + cuenta - 1;
  }
  if (vmax - vmin >= kMaxVerticesPorDibujo) {
    return Rechazar(8, "rango de vertices demasiado grande");
  }
  const uint32_t vertices = vmax - vmin + 1;

  // Bytes of each vertex binding in guest memory.
  struct Origen {
    const uint8_t* datos;
    xenos::Endian orden;
    uint32_t bytes;
  };
  std::array<Origen, 16> origenes{};
  uint32_t bytes_vertices = 0;
  for (size_t b = 0; b < entrada->enlaces.size(); ++b) {
    const EntradaVerticesDk::Enlace& enlace = entrada->enlaces[b];
    const uint32_t d0 = r[kRegFetch + enlace.ranura * 2];
    const uint32_t d1 = r[kRegFetch + enlace.ranura * 2 + 1];
    if ((d0 & 0x3) != uint32_t(xenos::FetchConstantType::kVertex)) {
      return Rechazar(10, "fetch constant de vertices invalida");
    }
    const uint64_t direccion = uint64_t(d0 & 0x1FFFFFFC);
    const uint64_t disponibles = uint64_t((d1 >> 2) & 0xFFFFFF) * 4;
    uint64_t inicio = 0;
    uint64_t necesarios = 0;
    if (enlace.zancada) {
      inicio = uint64_t(vmin) * enlace.zancada;
      necesarios = uint64_t(vertices) * enlace.zancada;
      if (inicio + necesarios > disponibles) {
        static uint32_t v259_clip_logs = 0;
        if (v259_clip_logs < 16) {
          ++v259_clip_logs;
          REXLOG_INFO("[v259] vertex stream clamped without stride truncation: VS {:016X} tipo {} con_idx {} "
                      "cuenta {} vmin {} vmax {} stride {} inicio {} necesarios {} disponibles {}",
                      p.vs ? p.vs->huella : 0ull, tipo, con_indices, cuenta, vmin, vmax, enlace.zancada, inicio,
                      necesarios, disponibles);
        }
        // Keep all remaining valid bytes up to disponibles (which is already 4-byte aligned). Rounding down to a
        // whole multiple of stride truncated the last vertex when its used attributes (e.g. float2 pos = 8B in a
        // 16B stride) fit inside disponibles without trailing padding, zeroing corner v3=(+1,-1) to (0,0) and
        // collapsing the lower-right triangle of full-screen post-process quads along the y=x diagonal.
        necesarios = disponibles > inicio ? (disponibles - inicio) : 0;
      } else if (p.vs && (p.vs->huella == 0x500CA3FFB999191Eull || p.vs->huella == 0x507C42CA1EDA52B7ull)) {
        static uint32_t v259_quad_logs = 0;
        if (v259_quad_logs < 8) {
          ++v259_quad_logs;
          REXLOG_INFO("[v259] 1E1 fullscreen VS {:016X}: tipo {} con_idx {} cuenta {} vmin {} vmax {} stride {} "
                      "necesarios {} disponibles {} modo_sc {:08X}",
                      p.vs->huella, tipo, con_indices, cuenta, vmin, vmax, enlace.zancada, necesarios, disponibles,
                      modo_sc);
        }
      }
    } else {
      // Zero-stride stream: every vertex reads the same address. Upload the span its attributes can read (the
      // largest offset plus a full 16-byte attribute), clamped to the fetch's buffer.
      uint64_t span = 0;
      uint32_t n_atributos = 0;
      for (const EntradaVerticesDk::Atributo& atributo : entrada->lista) {
        if (atributo.enlace == b) {
          span = std::max<uint64_t>(span, uint64_t(atributo.offset) + 16);
          ++n_atributos;
        }
      }
      if (!span) {
        span = 16;
      }
      if (span > disponibles) {
        Avisar(11, "vertices mas alla del final de su bufer: se recorta");
      }
      necesarios = std::min(span, disponibles);
      static bool avisado_zancada_cero = false;
      if (!avisado_zancada_cero && necesarios) {
        avisado_zancada_cero = true;
        REXLOG_INFO("[deko3d] flujo de vertices con zancada 0 aceptado: VS {} huella {:016X}, flujo {}, {} "
                    "atributos, span {} B, {} vertices",
                    p.vs->numero, p.vs->huella, b, n_atributos, necesarios, vertices);
      }
    }
    if (!necesarios || direccion + inicio + necesarios > kMemoriaFisica) {
      return Rechazar(12, "vertices fuera de la memoria");
    }
    origenes[b] = {memoria_->TranslatePhysical(uint32_t(direccion + inicio)), static_cast<xenos::Endian>(d1 & 0x3),
                   uint32_t(necesarios)};
    // Reserve +16 trailing zero-padded bytes per stream so Maxwell's hardware vertex-fetch bounds check never zeroes
    // the last vertex when a 12B/16B attribute (FLOAT3/FLOAT4) is declared on a narrower stride (e.g. 8B float2).
    bytes_vertices += ((uint32_t(necesarios) + 16) + 15) & ~15u;
  }

    if (color_alias_fast_clear) {
    const DkVtxAttribState& ap = entrada->atributos[0];
    if (!ap.isFixed && ap.bufferId < entrada->enlaces.size() &&
        (ap.size == DkVtxAttribSize_3x32 || ap.size == DkVtxAttribSize_4x32) &&
        ap.type == DkVtxAttribType_Float) {
      const uint32_t stride = entrada->enlaces[ap.bufferId].zancada;
      const Origen& org = origenes[ap.bufferId];
      float xmin = 1e30f, ymin = 1e30f, xmax = -1e30f, ymax = -1e30f, z0 = 0.0f;
      uint32_t leidos = 0;
      const uint32_t n_leer = stride ? vertices : 1u;
      for (uint32_t vi = 0; vi < n_leer; ++vi) {
        const size_t off = size_t(vi) * stride + ap.offset;
        if (off + 12 > org.bytes) {
          break;
        }
        uint32_t w0, w1, w2;
        std::memcpy(&w0, org.datos + off, 4);
        std::memcpy(&w1, org.datos + off + 4, 4);
        std::memcpy(&w2, org.datos + off + 8, 4);
        const float fx = Flotante(xenos::GpuSwap(w0, org.orden));
        const float fy = Flotante(xenos::GpuSwap(w1, org.orden));
        const float fz = Flotante(xenos::GpuSwap(w2, org.orden));
        xmin = std::min(xmin, fx);
        xmax = std::max(xmax, fx);
        ymin = std::min(ymin, fy);
        ymax = std::max(ymax, fy);
        if (leidos == 0) {
          z0 = fz;
        }
        ++leidos;
      }
      if (leidos > 0) {
        const uint32_t prev_ancho = g_.pase_ancho, prev_alto = g_.pase_alto;
        const float prev_escala = pase_escala_;
        g_.pase_ancho = color_alias_fast_clear->ancho;
        g_.pase_alto = color_alias_fast_clear->alto;
        pase_escala_ = 2.0f;
        float vp_2x[6], ndc_2x[4];
        DkScissor sc_2x;
        const uint32_t vacio_2x =
            CalcularEncuadre(r, r[gr::XE_GPU_REG_PA_CL_VTE_CNTL], sin_recorte, modo_sc, vp_2x, ndc_2x, sc_2x);
        g_.pase_ancho = prev_ancho;
        g_.pase_alto = prev_alto;
        pase_escala_ = prev_escala;
        if (!vacio_2x) {
          float hpx = 0.0f, hpy = 0.0f;
          if (!(r[gr::XE_GPU_REG_PA_SU_VTX_CNTL] & 0x1)) {
            hpx = 2.0f / vp_2x[2];
            hpy = -2.0f / std::abs(vp_2x[3]);
          }
          const float nx0 = xmin * ndc_2x[0] + ndc_2x[2] + hpx;
          const float nx1 = xmax * ndc_2x[0] + ndc_2x[2] + hpx;
          const float ny0 = ymin * ndc_2x[1] + ndc_2x[3] + hpy;
          const float ny1 = ymax * ndc_2x[1] + ndc_2x[3] + hpy;
          const float fx0 = vp_2x[0] + (nx0 * 0.5f + 0.5f) * vp_2x[2];
          const float fx1 = vp_2x[0] + (nx1 * 0.5f + 0.5f) * vp_2x[2];
          const float fy0 = vp_2x[1] + (0.5f - ny0 * 0.5f) * vp_2x[3];
          const float fy1 = vp_2x[1] + (0.5f - ny1 * 0.5f) * vp_2x[3];
          int32_t rx0 = int32_t(std::lround(std::min(fx0, fx1)));
          int32_t rx1 = int32_t(std::lround(std::max(fx0, fx1)));
          int32_t ry0 = int32_t(std::lround(std::min(fy0, fy1)));
          int32_t ry1 = int32_t(std::lround(std::max(fy0, fy1)));
          rx0 = std::max(rx0, int32_t(sc_2x.x));
          ry0 = std::max(ry0, int32_t(sc_2x.y));
          rx1 = std::min(rx1, int32_t(sc_2x.x + sc_2x.width));
          ry1 = std::min(ry1, int32_t(sc_2x.y + sc_2x.height));
          if (rx1 > rx0 && ry1 > ry0) {
            const bool clip_space_def = (r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL] >> 19) & 0x1;
            const float z_ndc = (sin_recorte || clip_space_def) ? z0 : (z0 * 0.5f + 0.5f);
            const float z_vp =
                sin_recorte ? std::clamp(z_ndc, 0.0f, 1.0f)
                            : std::clamp(vp_2x[4] + z_ndc * (vp_2x[5] - vp_2x[4]), 0.0f, 1.0f);
            const uint32_t z24 = uint32_t(std::lround(double(z_vp) * 16777215.0));
            const uint32_t s8 = r[gr::XE_GPU_REG_RB_STENCILREFMASK] & 0xFFu;
            const uint32_t raw32 = (z24 << 8) | s8;
            float rgba[4];
            DecodificarColorBorradoDestino(color_alias_fmt_guest, raw32, rgba);
            AntesDeCambiarDestino(color_alias_fast_clear);
            RestaurarContenido(*color_alias_fast_clear, false);
            HacerBorradoPendiente(*color_alias_fast_clear);
            CompletarBanda(*color_alias_fast_clear, uint32_t(ry1), false, 0);
            AsegurarTrabajo();
            EmitirCieloPendiente();
            AntesDe3D();
            MarcarGpu(kGpuBorrados);
            DkCmdBuf cmd_c = nucleo_.comandos();
            DkImageView v_init;
            dkImageViewDefaults(&v_init, &color_alias_fast_clear->imagen);
            const DkScissor rect_c{uint32_t(rx0), uint32_t(ry0), uint32_t(rx1 - rx0), uint32_t(ry1 - ry0)};
            dkCmdBufBindRenderTarget(cmd_c, &v_init, nullptr);
            dkCmdBufSetScissors(cmd_c, 0, &rect_c, 1);
            dkCmdBufClearColorFloat(cmd_c, 0, DkColorMask_RGBA, rgba[0], rgba[1], rgba[2], rgba[3]);
            color_alias_fast_clear->alto_usado =
                std::max(color_alias_fast_clear->alto_usado, uint32_t(ry1));
            OlvidarEstado();
            static uint32_t v258_alias_logs = 0;
            if (v258_alias_logs < 16) {
              ++v258_alias_logs;
              REXLOG_INFO("[v258] depth-aliased color fast-clear: base {:03X} fmt {} {}x{} rect {},{} {}x{} "
                          "raw {:08X} rgba ({:.3f},{:.3f},{:.3f},{:.3f}) msaa {}",
                          uint32_t(r[gr::XE_GPU_REG_RB_DEPTH_INFO] & 0xFFF), color_alias_fmt_guest,
                          color_alias_fast_clear->ancho, color_alias_fast_clear->alto, rx0, ry0, rx1 - rx0,
                          ry1 - ry0, raw32, rgba[0], rgba[1], rgba[2], rgba[3], msaa_surface);
            }
            return true;
          }
        }
      }
    } else {
      REXLOG_WARN("[v258] color_alias_fast_clear unexpected pos attrib: fixed={} size={} type={}",
                  uint32_t(ap.isFixed), uint32_t(ap.size), uint32_t(ap.type));
    }
    return true;
  }

  // --- RectangleList (type 8): three guest corners per rectangle become six host vertices (two triangles). The
  // generated wrapper VS (rectangle_spirv.h) loads each input three times (once per guest corner) and extrapolates
  // the fourth corner; each vertex stream is expanded to 18 records per rectangle: q * 18 + v * 3 + c.
  const EntradaShader* vs_dibujo = p.vs;
  const EntradaVerticesDk* entrada_dibujo = entrada;
  std::array<std::vector<uint8_t>, 16> datos_rectangulo;
  std::array<bool, 16> rectangulo_expandido{};
  if (tipo == 8) {
    VsRectangulo* rect_vs = RectanguloDe(*p.vs);
    if (!rect_vs || rect_vs->fallo) {
      return Rechazar(108, "VS de RectangleList con interfaz no soportada");
    }
    const EntradaVerticesDk* entrada_rect = EntradaRectangulo(*entrada, rect_vs->expansion);
    if (!entrada_rect) {
      return Rechazar(108, "RectangleList: entrada de vertices no soportada");
    }
    if (cuenta % 3 != 0) {
      return Rechazar(108, "RectangleList: cuenta que no es multiplo de 3");
    }
    const uint32_t rectangulos = cuenta / 3;
    if (!rectangulos) {
      return true;
    }
    const uint32_t rebanada = nucleo_.config().mb_subida << 20;
    std::array<uint32_t, 16> bytes_rectangulo{};
    uint64_t total_rectangulo = 0;
    for (size_t b = 0; b < entrada->enlaces.size(); ++b) {
      const uint32_t zancada = entrada->enlaces[b].zancada;
      if (!zancada) {
        bytes_rectangulo[b] = origenes[b].bytes;  // zero stride: the same record feeds every vertex
      } else {
        if (zancada > 2048 / 3) {  // the expanded stride (3 * zancada) stays within 2048
          return Rechazar(108, "RectangleList: zancada de vertice demasiado grande");
        }
        const uint64_t bytes = uint64_t(rectangulos) * 18 * zancada;
        if (bytes > rebanada) {
          return Rechazar(108, "RectangleList: stream expandido demasiado grande");
        }
        bytes_rectangulo[b] = uint32_t(bytes);
      }
      total_rectangulo += (uint64_t(bytes_rectangulo[b]) + 15) & ~uint64_t(15);
    }
    if (total_rectangulo > rebanada) {
      return Rechazar(108, "RectangleList: streams expandidos demasiado grandes");
    }
    bool ok = true;
    for (size_t b = 0; b < entrada->enlaces.size() && ok; ++b) {
      const uint32_t zancada = entrada->enlaces[b].zancada;
      if (!zancada) {
        continue;  // zero stride: the same record feeds every vertex, nothing to expand
      }
      auto& datos = datos_rectangulo[b];
      datos.resize(bytes_rectangulo[b]);
      const uint8_t* const origen_datos = origenes[b].datos;
      const uint32_t origen_bytes = origenes[b].bytes;
      for (uint32_t q = 0; q < rectangulos && ok; ++q) {
        for (uint32_t c = 0; c < 3; ++c) {
          const uint32_t posicion = q * 3 + c;
          uint32_t guest_index;
          if (con_indices) {
            if (indices_de_16) {
              uint16_t crudo;
              std::memcpy(&crudo, indices_datos + size_t(posicion) * 2, 2);
              guest_index =
                  indices_orden == xenos::Endian::k8in16 ? uint32_t(std::byteswap(crudo)) : uint32_t(crudo);
            } else if (indices32) {
              uint32_t crudo;
              std::memcpy(&crudo, indices_datos + size_t(posicion) * 4, 4);
              guest_index = xenos::GpuSwap(crudo, indices_orden) & 0xFFFFFF;
            } else {
              uint16_t crudo;
              std::memcpy(&crudo, indices_datos + size_t(posicion) * 2, 2);
              guest_index = xenos::GpuSwap(crudo, indices_orden);
            }
            if (reinicio && guest_index == indice_reinicio) {
              ok = false;
              break;
            }
            guest_index = (guest_index + desplazamiento) & 0xFFFFFF;
          } else {
            guest_index = desplazamiento + posicion;
          }
          if (guest_index < vmin) {
            ok = false;
            break;
          }
          const uint64_t offset = uint64_t(guest_index - vmin) * zancada;
          if (offset + zancada > origen_bytes) {
            ok = false;
            break;
          }
          for (uint32_t v = 0; v < 6; ++v) {
            std::memcpy(datos.data() + (size_t(q) * 18 + size_t(v) * 3 + c) * zancada, origen_datos + offset,
                        zancada);
          }
        }
      }
      if (ok) {
        origenes[b].datos = datos.data();
        origenes[b].bytes = bytes_rectangulo[b];
        rectangulo_expandido[b] = true;
      }
    }
    if (!ok) {
      return Rechazar(108, "RectangleList: esquina fuera de su stream");
    }
    bytes_vertices = 0;
    for (size_t b = 0; b < entrada->enlaces.size(); ++b) {
      bytes_vertices += ((bytes_rectangulo[b] + 16) + 15) & ~15u;
    }
    static bool avisado_rectangulo = false;
    if (!avisado_rectangulo) {
      avisado_rectangulo = true;
      REXLOG_INFO("[deko3d] RectangleList aceptado: VS n{} huella {:016X}, {} rectangulos ({} vertices), {} entradas, "
                  "{} atributos, {} bytes de vertices",
                  p.vs->numero, p.vs->huella, rectangulos, rectangulos * 6, rect_vs->expansion.inputs.size(),
                  entrada_rect->n_atributos, bytes_vertices);
    }
    vs_dibujo = &rect_vs->entrada;
    entrada_dibujo = entrada_rect;
    cuenta = rectangulos * 6;
    con_indices = false;
    vmin = 0;
    vmax = cuenta - 1;
  }

  cortar_etapa(0);
  // --- Textures and samplers (they may move on to the next work slot: before anything this draw records)
  AsegurarTrabajo();
  // nfsmw_nativo_sombra_minimo: the texture with the cars, which is sampled paired with the world's (0 = none).
  const uint32_t dir_coches = ps ? DireccionSombraCoches() : 0;
  bool sombra_minimo_dibujo = false;
  uint32_t compartidas[kPalabrasCompartidas] = {};
  std::array<DkResHandle, 32> texturas{};
  uint32_t n_texturas = 0;
  uint32_t tex0_ancho = 0, tex0_alto = 0, tex0_formato = 0, tex0_sampler = 0;  // for the GPU profile
  // v94: per-register sampler info for the postps diagnostic (S0..S15 dimensions and guest texture format).
  uint32_t probe_sam_ancho[16] = {}, probe_sam_alto[16] = {}, probe_sam_formato[16] = {};
  int32_t probe_sam_exp[16] = {};
  // The previous draw's answer, when this one has the same pixel shader and the same fetch words for its samplers
  // and nothing about textures changed since (same work, same texture generation, every answer still valid, no
  // read of the cars' shadow texture, whose reads feed the shadow minimum's guard).
  bool texturas_reusadas = false;
  uint16_t vistas_firmadas = 0;
  const bool debug_probe_120 = REXCVAR_GET(t3dotm_debug_probes) && fotograma_ != 0 && (fotograma_ % 120) == 0;
  if (ps && !debug_probe_120 && texturas_previas_.ps == ps && texturas_previas_.trabajo == trabajo_ &&
      texturas_previas_.generacion == generacion_texturas_ &&
      (!texturas_previas_.usa_resuelta || texturas_previas_.generacion_resuelta == generacion_resueltas_) &&
      fotograma_ <= texturas_previas_.valido_hasta &&
      !texturas_previas_.toca_coches && texturas_previas_.dir_coches == dir_coches) {
    bool iguales = true;
    for (const SamplerShader& sampler : ps->samplers) {
      if (sampler.registro < 16 &&
          std::memcmp(texturas_previas_.fetch.data() + sampler.registro * 6, r + kRegFetch + uint32_t(sampler.registro) * 6,
                      sizeof(uint32_t) * 6) != 0) {
        iguales = false;
        break;
      }
    }
    if (iguales) {
      texturas = texturas_previas_.texturas;
      n_texturas = texturas_previas_.n_texturas;
      vistas_firmadas = texturas_previas_.vistas_firmadas;
      std::memcpy(compartidas + kPalabraInvTamano, texturas_previas_.inversos.data(), sizeof(texturas_previas_.inversos));
      tex0_ancho = texturas_previas_.tex0[0];
      tex0_alto = texturas_previas_.tex0[1];
      tex0_formato = texturas_previas_.tex0[2];
      tex0_sampler = texturas_previas_.tex0[3];
      texturas_reusadas = true;
      ++texturas_reusadas_;
    }
  }
  uint64_t valido_minimo = UINT64_MAX;
  bool toca_coches = false;
  bool usa_resuelta = false;
  if (ps && !texturas_reusadas) {
    for (const SamplerShader& sampler : ps->samplers) {
      if (sampler.registro >= 16) {
        continue;
      }
      const uint32_t* fetch = r + kRegFetch + uint32_t(sampler.registro) * 6;
      CacheFetch& cache = cache_fetch_[ClaveFetch(fetch) & (cache_fetch_.size() - 1)];
      const uint32_t base_fetch_4k = ((fetch[1] >> 12) << 12) & 0x1FFFFFFFu;
      const bool dir_es_resuelta = !resueltas_.empty() && resueltas_.count(base_fetch_4k) != 0;
      if (!(fotograma_ <= cache.valido_hasta && cache.generacion == generacion_texturas_ &&
            cache.es_resuelta == dir_es_resuelta &&
            (!dir_es_resuelta || cache.generacion_resuelta == generacion_resueltas_) &&
            std::memcmp(cache.fetch.data(), fetch, sizeof(cache.fetch)) == 0)) {
        bool puntual = false;
        uint32_t ancho = 0, alto = 0;
        uint64_t valido_hasta = fotograma_;
        const uint32_t ranura = PrepararTextura(fetch, sampler.tipo, ancho, alto, puntual, valido_hasta,
                                                cache.ranura_firmada);
        cache.valido_hasta = valido_hasta;
        cache.sampler = SamplerDe(fetch, puntual);
        cache.ranura = ranura;
        cache.ancho = ancho;
        cache.alto = alto;
        cache.fotograma = fotograma_;
        cache.generacion = generacion_texturas_;
        cache.generacion_resuelta = generacion_resueltas_;
        cache.es_resuelta = dir_es_resuelta;
        std::memcpy(cache.fetch.data(), fetch, sizeof(cache.fetch));
      }
      usa_resuelta |= cache.es_resuelta;
      valido_minimo = std::min(valido_minimo, cache.valido_hasta);
      const DkResHandle h = dkMakeTextureHandle(cache.ranura, cache.sampler);
      if (!tex0_ancho) {
        tex0_ancho = cache.ancho;
        tex0_alto = cache.alto;
        tex0_formato = fetch[1] & 0x3F;
        tex0_sampler = cache.sampler;
      }
      if (sampler.registro < 16) {
        probe_sam_ancho[sampler.registro] = cache.ancho;
        probe_sam_alto[sampler.registro] = cache.alto;
        probe_sam_formato[sampler.registro] = fetch[1] & 0x3F;
        int32_t exp_adj = int32_t((fetch[3] >> 13) & 0x3F);
        if (exp_adj & 0x20) {
          exp_adj -= 64;
        }
        probe_sam_exp[sampler.registro] = exp_adj;
      }
      texturas[sampler.registro] = h;
      n_texturas = std::max<uint32_t>(n_texturas, sampler.registro + 1u);
      // tfetch2DSombraMin's pair (binding 16 + R): the world's shadow map when the texture with the cars holds the
      // cars only, the texture itself otherwise (the minimum with itself is the same texel).
      const bool capaz = ps->sombra_minimo && sampler.mapa_sombras &&
                         ((fetch[5] >> 9) & 0x3) == uint32_t(xenos::DataDimension::k2DOrStacked);
      // Binding 16+R is reserved for shadow-min pairs whenever this shader uses that path.
      // Otherwise it may carry the SNORM view for kSigned sampling.
      bool signed_pair_selected = cache.ranura_firmada != 0 && !capaz;
      DkResHandle pareja_h = signed_pair_selected
                                 ? dkMakeTextureHandle(cache.ranura_firmada, cache.sampler)
                                 : h;
      if (dir_coches && (fetch[0] & 0x3) == uint32_t(xenos::FetchConstantType::kTexture) &&
          (((fetch[1] >> 12) << 12) & 0x1FFFFFFF) == dir_coches) {
        toca_coches = true;
        // Every read of it is reported, also from shaders that cannot take the minimum: that is the guard.
        if (const ImagenDk* pareja = CompaneraSombraCoches(capaz, ps->numero); pareja && capaz) {
          pareja_h = dkMakeTextureHandle(VistaDe(*pareja, (fetch[3] >> 1) & 0xFFF, kSwizzleParejaSombra), cache.sampler);
          sombra_minimo_dibujo = true;
          signed_pair_selected = false;
        }
      }
      if (capaz || signed_pair_selected) {
        texturas[16 + sampler.registro] = pareja_h;
        n_texturas = std::max<uint32_t>(n_texturas, 16u + sampler.registro + 1u);
      }
      if (signed_pair_selected) vistas_firmadas |= uint16_t(1u << sampler.registro);
      const float inv[2] = {cache.ancho ? 1.0f / float(cache.ancho) : 0.0f,
                            cache.alto ? 1.0f / float(cache.alto) : 0.0f};
      std::memcpy(compartidas + kPalabraInvTamano + sampler.registro * 2, inv, sizeof(inv));
    }
    texturas_previas_.ps = ps;
    texturas_previas_.trabajo = trabajo_;
    texturas_previas_.generacion = generacion_texturas_;
    texturas_previas_.generacion_resuelta = generacion_resueltas_;
    texturas_previas_.valido_hasta = valido_minimo;
    texturas_previas_.toca_coches = toca_coches || sombra_minimo_dibujo;
    texturas_previas_.usa_resuelta = usa_resuelta;
    texturas_previas_.dir_coches = dir_coches;
    std::memcpy(texturas_previas_.fetch.data(), r + kRegFetch, sizeof(uint32_t) * 96);
    texturas_previas_.texturas = texturas;
    texturas_previas_.vistas_firmadas = vistas_firmadas;
    texturas_previas_.n_texturas = n_texturas;
    std::memcpy(texturas_previas_.inversos.data(), compartidas + kPalabraInvTamano, sizeof(texturas_previas_.inversos));
    texturas_previas_.tex0 = {tex0_ancho, tex0_alto, tex0_formato, tex0_sampler};
  }

  cortar_etapa(1);
  // --- Upload space for everything this draw needs from here on, all in one slot
  const uint32_t bytes_indices =
      con_indices && !indices_almacen.gpu ? (indices_de_16 ? n_indices * 2 : n_indices * 4) : 0;
  const uint32_t bytes_vs = std::min<uint32_t>(vs_dibujo->constantes_bytes, kRegistrosConstantes * 4);
  const uint32_t bytes_ps = ps ? std::min<uint32_t>(ps->constantes_bytes, kRegistrosConstantes * 4) : 0;
  const uint32_t necesarios = bytes_vertices + bytes_indices + 16 + 3 * DK_UNIFORM_BUF_ALIGNMENT +
                              std::max(bytes_vs, kUboBytesVs) + std::max(bytes_ps, kUboBytesPs) + kUboBytesCompartidas;
  const uint32_t rebanada = nucleo_.config().mb_subida << 20;
  if (necesarios > rebanada) {
    return Rechazar(13, "dibujo mayor que el anillo de subida");
  }
  if (nucleo_.SubidaLibre() < necesarios) {
    CambiarDeRanura();
  }

  // --- Render targets
  const bool pass_changed = !g_.pase_valido || std::memcmp(g_.pase, claves, sizeof(claves)) != 0;
  if (pass_changed && probe_pase_activo_) {
    probe_.EndDraw(nucleo_);
    probe_pase_activo_ = 0;
  }
  if (pass_changed) {
    // v95: in the wedge state the guest does not resolve 1E1g3 (the exact 3C2 scene copy) into the shared 1040x592
    // temp after resolving the bright 1E1g12 there; 3D5f2 then samples the bright 1E1g12 content as its scene input
    // and outputs the white wedge. Re-do the resolve the normal frames do, just before 3D5f2, only when missing.
    if (falta_resuelta_escena_ && ultima_resuelta_1e1g12_fotograma_ == fotograma_ && claves[0] &&
        (((claves[0] >> 24) & 0xFFF) == 0x3D5) && (((claves[0] >> 16) & 0xF) == 2)) {
      ImagenDk* escena = DestinoColor(0x1E1, 3, 1040);
      auto it = resueltas_.find(ultima_resuelta_1e1g12_);
      if (escena && it != resueltas_.end() && it->second.escrita &&
          Copiar3D(*escena, 0, 0, 1040, 592, it->second.imagen, 0, 0, escala_ultima_resuelta_1e1g12_)) {
        ++it->second.imagen.version;
        SombraMinimoResueltaEscrita(ultima_resuelta_1e1g12_);
        ++escena_resuelta_inyectada_;
        if (debug_probe_120) {
          REXLOG_INFO("T3DOTM frame {} injected missing 1E1g3->{:08X} scene resolve before 3D5f2 (scale {})",
                      fotograma_, ultima_resuelta_1e1g12_, escala_ultima_resuelta_1e1g12_);
        }
      }
      falta_resuelta_escena_ = false;
    }
    if (!EmpezarPase(claves, pitch)) {
      return false;
    }
    pase_escala_ = escala_pase_dibujo;
    if (escala_pase_dibujo != 1.0f) {
      static uint32_t v258_depth_logs = 0;
      if (v258_depth_logs < 16) {
        ++v258_depth_logs;
        REXLOG_INFO("[v258] 4xMSAA half-pitch depth/stencil fast-clear redirected: D={:03X}f{} full_pitch={} "
                    "depth_ctrl={:08X} stencil={:02X} msaa={}",
                    uint32_t((claves[4] >> 24) & 0xFFF), uint32_t((claves[4] >> 16) & 0x1), pitch,
                    control_profundidad, r[gr::XE_GPU_REG_RB_STENCILREFMASK] & 0xFFu, msaa_surface);
      }
    }
    if (debug_probe_120) {
      REXLOG_INFO("T3DOTM frame {} pass-begin C0={:03X}f{} D={:03X}f{} pitch={} mask={:04X}", fotograma_,
                  claves[0] ? uint32_t((claves[0] >> 24) & 0xFFF) : 0u,
                  claves[0] ? uint32_t((claves[0] >> 16) & 0xF) : 0u,
                  claves[4] ? uint32_t((claves[4] >> 24) & 0xFFF) : 0u,
                  claves[4] ? uint32_t((claves[4] >> 16) & 0x1) : 0u, pitch, mascaras);
    }
  }
  if (debug_probe_120) {
    const uint64_t base0 = claves[0] ? ((claves[0] >> 24) & 0xFFF) : 0;
    const uint64_t fmt0 = claves[0] ? ((claves[0] >> 16) & 0xF) : 0;
    const uint64_t base4 = claves[4] ? ((claves[4] >> 24) & 0xFFF) : 0;
    const uint64_t fmt4 = claves[4] ? ((claves[4] >> 16) & 0x1) : 0;
    const uint64_t clave = base0 | (fmt0 << 12) | (base4 << 16) | (fmt4 << 28) | (uint64_t(pitch) << 32) |
                           (uint64_t(mascaras & 0xFFFF) << 46);
    ++probe_dibujos_por_pase_[clave];
  }
  DkCmdBuf cmd = nucleo_.comandos();

  // --- Framing (cached while generacion_encuadre and the pass do not change)
  const uint32_t vte = r[gr::XE_GPU_REG_PA_CL_VTE_CNTL];
  float viewport[6];
  float ndc[4];
  DkScissor tijera;
  uint32_t vacio;
  if (encuadre_generacion_ == p.generacion_encuadre && encuadre_pase_serie_ == g_.pase_serie) {
    std::memcpy(viewport, encuadre_viewport_, sizeof(viewport));
    std::memcpy(ndc, encuadre_ndc_, sizeof(ndc));
    tijera = encuadre_tijera_;
    vacio = encuadre_vacio_;
  } else {
    vacio = CalcularEncuadre(r, vte, sin_recorte, modo_sc, viewport, ndc, tijera);
    std::memcpy(encuadre_viewport_, viewport, sizeof(viewport));
    std::memcpy(encuadre_ndc_, ndc, sizeof(ndc));
    encuadre_tijera_ = tijera;
    encuadre_vacio_ = vacio;
    encuadre_generacion_ = p.generacion_encuadre;
    encuadre_pase_serie_ = g_.pase_serie;
  }
  if (vacio) {
    return true;  // empty viewport or scissor
  }
  // The useful area of the bound targets: nothing is drawn below the scissor. If this draw reaches rows the last
  // clear of a target left as they were, they are cleared first (nfsmw_dk_borrar_area_util).
  {
    const uint32_t hasta = tijera.y + tijera.height;
    for (uint32_t i = 0, indice = 0; i < 4; ++i) {
      if (ImagenDk* imagen = imagenes_pase_[i]) {
        CompletarBanda(*imagen, hasta, true, indice++);
      }
    }
    if (imagenes_pase_[4]) {
      CompletarBanda(*imagenes_pase_[4], hasta, true, 0);
    }
  }

  // --- Specialization and shared constants
  // v194: feed post-swizzle TextureSign codes to the translated pixel shader. Each sampler
  // gets one byte (2 bits per output component) in shared words 120/121/124/125. Codes 2 and 3
  // are decoded in shader as unsigned-biased (2*u-1) and gamma; code 1 (signed) is logged and
  // remains unsupported pending a signed-view implementation. This replaces the old gamma-only
  // nibble table, which could not distinguish signed / unsigned-biased from gamma.
  uint32_t gamma_masks[2] = {0, 0};
  uint32_t biased_masks[2] = {0, 0};
  uint32_t texture_sign_words[4] = {};
  bool texture_sign_decode = false;
  bool signed_pair_decode = false;
  if (ps) {
    for (const SamplerShader& sampler : ps->samplers) {
      if (sampler.registro >= 16) {
        continue;
      }
      const uint32_t* fetch = r + kRegFetch + uint32_t(sampler.registro) * 6;
      if ((fetch[0] & 3u) != uint32_t(xenos::FetchConstantType::kTexture)) continue;
      uint32_t gamma_bits = 0;
      uint32_t biased_bits = 0;
      uint32_t legacy_bits = 0;
      // TextureSign is attached to the FETCH SOURCE component, while the shader's
      // t3dotmDecodeTextureGamma mask is indexed by the post-fetch output component.
      // The image view applies this swizzle before the shader helper runs. Mapping
      // sign_x/y/z/w directly to output R/G/B/A therefore gamma-decodes the wrong
      // channels whenever the guest fetch swizzle is not identity (common for Xenos
      // packed formats such as 0x688 BGRA and channel-replicating normal maps).
      const uint32_t fetch_swizzle = (fetch[3] >> 1) & 0xFFFu;
      for (uint32_t output_channel = 0; output_channel < 4; ++output_channel) {
        const uint32_t source_channel = (fetch_swizzle >> (output_channel * 3)) & 7u;
        uint32_t sign = source_channel < 4 ? ((fetch[0] >> (2 + source_channel * 2)) & 3u) : 0u;
        if (sign == uint32_t(xenos::TextureSign::kSigned) &&
            !(vistas_firmadas & uint16_t(1u << sampler.registro))) {
          sign = uint32_t(xenos::TextureSign::kUnsigned);
        } else if (sign == uint32_t(xenos::TextureSign::kSigned)) {
          signed_pair_decode = true;
        }
        if (((fetch[0] >> (2 + output_channel * 2)) & 3u) == 3u) {
          legacy_bits |= uint32_t(1) << output_channel;
        }
        if (sign == uint32_t(xenos::TextureSign::kGamma)) gamma_bits |= uint32_t(1) << output_channel;
        if (sign == uint32_t(xenos::TextureSign::kUnsignedBiased)) biased_bits |= uint32_t(1) << output_channel;
        const uint32_t word = sampler.registro < 8 ? sampler.registro / 4 : 2 + (sampler.registro - 8) / 4;
        const uint32_t byte_shift = (sampler.registro % 4) * 8;
        texture_sign_words[word] |= sign << (byte_shift + output_channel * 2);
        texture_sign_decode |= sign == uint32_t(xenos::TextureSign::kGamma) ||
                               sign == uint32_t(xenos::TextureSign::kUnsignedBiased);
      }
      if (gamma_bits != legacy_bits) {
        static uint32_t v193_swizzle_logs = 0;
        if (v193_swizzle_logs < 24) {
          ++v193_swizzle_logs;
          REXLOG_INFO("[v194] gamma-sign swizzle frame {} target {:03X} sampler {} fetch {:08X} "
                      "swizzle {:03X} mask {:X}->{:X}",
                      fotograma_, uint32_t((claves[0] >> 24) & 0xFFF), sampler.registro,
                      fetch[0], fetch_swizzle, legacy_bits, gamma_bits);
        }
      }
      gamma_masks[sampler.registro / 8] |= gamma_bits << (4 * (sampler.registro % 8));
      biased_masks[sampler.registro / 8] |= biased_bits << (4 * (sampler.registro % 8));
    }
  }
  if (REXCVAR_GET(nfsmw_dk_diag_no_texture_sign)) {
    gamma_masks[0] = gamma_masks[1] = 0;
    biased_masks[0] = biased_masks[1] = 0;
    for (uint32_t& word : texture_sign_words) word = 0;
    texture_sign_decode = false;
    signed_pair_decode = false;
  }
  uint32_t especializacion = entrada_dibujo->especializacion;
  if (texture_sign_decode) {
    especializacion |= kSpecGammaTex;
  }
  if (signed_pair_decode) {
    especializacion |= kSpecSignedFetch;
  }
  static const bool inv_tamano = REXCVAR_GET(nfsmw_nativo_inv_tamano_tex);
  static const bool pcf_barato = REXCVAR_GET(nfsmw_nativo_pcf_barato);
  if (inv_tamano) {
    especializacion |= kSpecInvTamanoTex;
  }
  if (pcf_barato) {
    especializacion |= kSpecPcfBarato;
  }
  if (sombra_minimo_dibujo) {
    especializacion |= kSpecSombraMinimo;
  }
  // nfsmw_nativo_sombra_minimo: a draw of the shadow map's car pass must leave in depth exactly the minimum of what was
  // there and of its fragments (no stencil and, if it writes Z, a NEVER, LESS or LEQUAL test).
  if (pase_coches_sombra_) {
    const uint32_t control_z = claves[4] ? control_profundidad : 0;
    const bool escribe_z = ((control_z >> 1) & 0x1) && ((control_z >> 2) & 0x1);
    const uint32_t funcion_z = (control_z >> 4) & 0x7;
    DibujoDeCochesSombra(!(control_z & 0x1) && (!escribe_z || funcion_z == 0 || funcion_z == 1 || funcion_z == 3),
                         control_z);
  }
  const uint32_t control_color = r[gr::XE_GPU_REG_RB_COLORCONTROL];
  float umbral_alfa = 0.0f;
  uint32_t funcion_alfa = 7;  // always
  if (ps && ((control_color >> 3) & 0x1) && (control_color & 0x7) != 7) {
    umbral_alfa = Flotante(r[gr::XE_GPU_REG_RB_ALPHA_REF]);
    funcion_alfa = control_color & 0x7;
    especializacion |= 0x2 | ((funcion_alfa & 0x7u) << kSpecFuncionAlfaDesplazamiento);
  }
  // nfsmw_nativo_sin_desenfoque: the race's final composite without its radial blur (the Vulkan path's
  // composicion_sin_desenfoque; its texture side only feeds the lazy depth copies, which this backend has not).
  // The game classifies its own passes (sky, bright pass, composite); a game with no effects classifies none.
  const rex::x360::ClasePase clase = ps ? hooks_.Clasificar(*ps) : rex::x360::ClasePase{};
  if (clase.sin_desenfoque) {
    especializacion |= kSpecSinDesenfoque;
  }
  uint32_t variante_ps = clase.variante;
  // nfsmw_nativo_z_temprana, the Vulkan path's rule: a pixel shader that can discard (alpha test or its own kill)
  // makes the GPU shade before testing depth, which only matters if the draw writes depth or stencil. When it only
  // tests depth, testing first is exact and hidden fragments are not shaded. Not for the bright pass and the
  // composite (full-screen, no depth). Game occlusion queries are not measured by this backend, so there is no
  // count to protect.
  if (ps && claves[4] && mascaras && REXCVAR_GET(nfsmw_nativo_z_temprana)) {
    const bool prueba_z = (control_profundidad >> 1) & 0x1;
    const bool escribe_z = prueba_z && ((control_profundidad >> 2) & 0x1);
    const bool estencil = control_profundidad & 0x1;
    const bool ps_escribe_z = ps->salidas & 0x10;
    const bool tardio = (especializacion & 0x2) || ps->descarta || ps_escribe_z;
    if (prueba_z && tardio && !escribe_z && !ps_escribe_z && !estencil && !clase.pantalla_completa_sin_z) {
      variante_ps |= kVarianteZTemprana;
      ++dibujos_z_temprana_;
    }
  }
  compartidas[64] = (r[kRegBooleanos] & 0xFFFF) | ((r[kRegBooleanos + 4] & 0xFFFF) << 16);
  compartidas[65] = 0;  // g_SwappedTexcoords
  compartidas[126] = r[gr::XE_GPU_REG_SHADER_CONSTANT_LOOP_00 + 31] & 0xFF;  // i31.x (byte 504)
  // g_ColorExpBias(I) = 2^bias: the RGBA output is scaled by RB_COLORn_INFO.color_exp_bias. The translated HLSL
  // (XMOW 0.1.23 shader_common.h) reads the bias from shared words 0..3 instead of using a specialization bit.
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t info = r[kInfoColor[i]];
    const int32_t bias = int32_t(info << 6) >> 26;  // 6-bit signed at bit 20
    compartidas[i] = uint32_t(bias) << 23;
  }
  // g_IndiceBase: the first vertex index of the draw; SV_VertexID counts from it after the -vmin base vertex.
  compartidas[122] = vmin;
  if (!(r[gr::XE_GPU_REG_PA_SU_VTX_CNTL] & 0x1)) {  // PixelCenter::kD3DZero
    const float medio[2] = {pase_escala_ / viewport[2], -pase_escala_ / std::abs(viewport[3])};
    std::memcpy(&compartidas[66], medio, sizeof(medio));
  }
  std::memcpy(&compartidas[68], &umbral_alfa, sizeof(umbral_alfa));
  compartidas[69] = funcion_alfa;
  std::memcpy(&compartidas[70], ndc, sizeof(ndc));
  // NDC Z (the Vulkan backend's ndc_scale[2]/ndc_offset[2]): with DX_CLIP_SPACE_DEF = 0 the guest clips in
  // OpenGL -W..W space; deko3d clips in 0..W, so the translated VS remaps Z with 0.5 and 0.5. With the bit set
  // (D3D clip space) the identity is used. With clipping disabled the XY no-clip path leaves Z untouched.
  {
    const bool clip_space_def = (r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL] >> 19) & 0x1;
    const float zscale = sin_recorte || clip_space_def ? 1.0f : 0.5f;
    const float zoffset = sin_recorte || clip_space_def ? 0.0f : 0.5f;
    std::memcpy(&compartidas[123], &zscale, sizeof(zscale));
    std::memcpy(&compartidas[127], &zoffset, sizeof(zoffset));
  }
  std::copy(entrada_dibujo->remapeos.begin(), entrada_dibujo->remapeos.end(), compartidas + 74);
  compartidas[120] = texture_sign_words[0];
  compartidas[121] = texture_sign_words[1];
  compartidas[124] = texture_sign_words[2];
  compartidas[125] = texture_sign_words[3];

  // --- The deferred sky (nfsmw_nativo_cielo_aplazado; the Vulkan path's criteria, explained there). The dome is the
  // sky's pixel shader, opaque, testing depth without writing it, no stencil, 480 indices, the first draw of the
  // scene's pass. It may be moved past a draw that is opaque and writes depth (the depth test then discards the sky
  // exactly where that draw painted); the first draw that is not, a pass change or a copy emits it first.
  bool opaco_en_todos = true;
  for (uint32_t i = 0; i < 4 && opaco_en_todos; ++i) {
    const uint32_t mascara_i = (mascaras >> (i * 4)) & 0xF;
    if (!mascara_i) {
      continue;
    }
    const uint32_t m = r[kMezcla[i]];
    const bool color_directo = (m & 0x1F) == 1 && ((m >> 8) & 0x1F) == 0 && ((m >> 5) & 0x7) == 0;
    const bool alfa_directo = ((m >> 16) & 0x1F) == 1 && ((m >> 24) & 0x1F) == 0 && ((m >> 21) & 0x7) == 0;
    if (((mascara_i & 0x7) && !color_directo) || ((mascara_i & 0x8) && !alfa_directo)) {
      opaco_en_todos = false;
    }
  }
  const bool prueba_z_dibujo = (control_profundidad >> 1) & 0x1;
  const bool escribe_z_dibujo = prueba_z_dibujo && ((control_profundidad >> 2) & 0x1) && claves[4];
  bool es_cielo = false;
  if (clase.cielo && mascaras) {
    const bool es_el_domo = CategoriaDeDestino(pitch, claves) == kGpuEscena && opaco_en_todos && prueba_z_dibujo &&
                            !escribe_z_dibujo && !(control_profundidad & 0x1) && !(ps->salidas & 0x10) &&
                            con_indices && n_indices == kIndicesDomoCielo && dibujos_en_pase_ == 0;
    if (es_el_domo && ++cielo_guardia_en_fotograma_ > 1 && cielo_guardia_ != kCieloDescartado) {
      cielo_guardia_ = kCieloDescartado;
      REXLOG_WARN("[deko3d] cielo: la guardia ve {} domos en el MISMO fotograma; no se aplaza nada en la sesion",
                  cielo_guardia_en_fotograma_);
    }
    static const bool aplazar_cielo = REXCVAR_GET(nfsmw_nativo_cielo_aplazado);
    es_cielo = aplazar_cielo && es_el_domo && cielo_guardia_ == kCieloAplazando;
  }
  if (cielo_pendiente_ && (es_cielo || !(opaco_en_todos && escribe_z_dibujo))) {
    EmitirCieloPendiente();  // before this draw binds anything
  }
  AntesDe3D();  // a transfer recorded since the pass began (a cubemap's faces) is finished first

  // --- Shaders
  const DkShader* vs = ShaderDe(*vs_dibujo, especializacion, ps ? InfoDe(*ps).interpoladores : 0u);
  const DkShader* fs = ps ? ShaderDe(*ps, especializacion, 0, variante_ps) : (fs_vacio_valido_ ? &fs_vacio_ : nullptr);
  if (!vs || !fs) {
    return Rechazar(60, "shader sin DKSH");
  }
  nucleo_.InvalidarCodigoSiHaceFalta();  // code copied in the middle of a frame (rex/ui/deko3d/nucleo.h)
  if (vs != g_.vs || fs != g_.ps) {
    const DkShader* shaders[2] = {vs, fs};
    dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, shaders, 2);
    g_.vs = vs;
    g_.ps = fs;
  }

  // --- Fixed state, each block only when it changes
  {
    DkRasterizerState rs = Ceros<DkRasterizerState>();
    dkRasterizerStateDefaults(&rs);
    const bool frente = modo_sc & 0x1, dorso = (modo_sc >> 1) & 0x1;
    rs.cullMode = frente && dorso ? DkFace_FrontAndBack : frente ? DkFace_Front : dorso ? DkFace_Back : DkFace_None;
    // PA_SU_SC_MODE_CNTL.face: 1 = clockwise is the front. deko3d decides the facing in framebuffer coordinates
    // (row 0 at the top) like Vulkan, and the window positions are the same with a flipped viewport.
    rs.frontFace = (modo_sc & 0x4) ? DkFrontFace_CW : DkFrontFace_CCW;
    rs.provokingVertex = DkProvokingVertex_First;  // the Vulkan path's
    rs.depthBiasEnableMask = con_sesgo ? DkPolygonFlag_All : 0;
    if (!g_.valido || !Iguales(rs, g_.raster)) {
      dkCmdBufBindRasterizerState(cmd, &rs);
      g_.raster = rs;
    }
  }
  // For the GPU profile's repeat test: a draw that blends nothing and writes no depth or stencil gives the same
  // image if it is drawn twice.
  bool repetible = true;
  {
    DkColorState cs = Ceros<DkColorState>();
    dkColorStateDefaults(&cs);
    DkColorWriteState cw = Ceros<DkColorWriteState>();
    cw.masks = 0;
    std::array<DkBlendState, 4> mezclas{};
    uint32_t n_colores = 0;
    for (uint32_t i = 0; i < 4; ++i) {
      if (!claves[i]) {
        continue;
      }
      const uint32_t m = r[kMezcla[i]] & 0x1FFF1FFF;
      const uint32_t mascara = (mascaras >> (i * 4)) & 0xF;
      const uint32_t fuente_c = m & 0x1F, op = (m >> 5) & 0x7, destino_c = (m >> 8) & 0x1F;
      const uint32_t fuente_a = (m >> 16) & 0x1F, op_a = (m >> 21) & 0x7, destino_a = (m >> 24) & 0x1F;
      // Blending only where it changes a written channel (the Vulkan backend's criterion).
      const bool color_directo = fuente_c == 1 && destino_c == 0 && op == 0;
      const bool alfa_directo = fuente_a == 1 && destino_a == 0 && op_a == 0;
      const bool mezcla = ((mascara & 0x7) && !color_directo) || ((mascara & 0x8) && !alfa_directo);
      dkColorStateSetBlendEnable(&cs, n_colores, mezcla);
      dkColorWriteStateSetMask(&cw, n_colores, mascara);
      DkBlendState& b = mezclas[n_colores];
      b = Ceros<DkBlendState>();
      if (mezcla) {
        b.colorBlendOp = OperacionDe(op);
        b.srcColorBlendFactor = FactorDe(fuente_c);
        b.dstColorBlendFactor = FactorDe(destino_c);
        b.alphaBlendOp = OperacionDe(op_a);
        b.srcAlphaBlendFactor = FactorDe(fuente_a);
        b.dstAlphaBlendFactor = FactorDe(destino_a);
      }
      ++n_colores;
    }
    repetible = cs.blendEnableMask == 0;
    if (!g_.valido || !Iguales(cs, g_.color)) {
      dkCmdBufBindColorState(cmd, &cs);
      g_.color = cs;
    }
    if (!g_.valido || !Iguales(cw, g_.mascaras)) {
      dkCmdBufBindColorWriteState(cmd, &cw);
      g_.mascaras = cw;
    }
    for (uint32_t i = 0; i < n_colores; ++i) {
      if ((cs.blendEnableMask >> i) & 0x1) {
        if (!g_.valido || !Iguales(mezclas[i], g_.mezclas[i])) {
          dkCmdBufBindBlendState(cmd, i, &mezclas[i]);
          g_.mezclas[i] = mezclas[i];
        }
      }
    }
  }
  {
    DkDepthStencilState ds = Ceros<DkDepthStencilState>();
    ds.depthCompareOp = DkCompareOp_Always;
    ds.stencilFrontFailOp = ds.stencilFrontPassOp = ds.stencilFrontDepthFailOp = DkStencilOp_Keep;
    ds.stencilBackFailOp = ds.stencilBackPassOp = ds.stencilBackDepthFailOp = DkStencilOp_Keep;
    ds.stencilFrontCompareOp = ds.stencilBackCompareOp = DkCompareOp_Always;
    if (claves[4]) {
      const uint32_t d = control_profundidad;
      ds.depthTestEnable = (d >> 1) & 0x1;
      ds.depthWriteEnable = ((d >> 1) & 0x1) && ((d >> 2) & 0x1);
      ds.depthCompareOp = DkCompareOp(((d >> 4) & 0x7) + 1);  // the Xenos functions in deko3d's order, from 1
      if (REXCVAR_GET(nfsmw_dk_diag_depth_always)) {
        ds.depthCompareOp = DkCompareOp_Always;
      }
      ds.stencilTestEnable = d & 0x1;
      if (REXCVAR_GET(nfsmw_dk_diag_no_stencil)) {
        ds.stencilTestEnable = false;
      }
      repetible = repetible && !ds.depthWriteEnable && !ds.stencilTestEnable;
      ds.stencilFrontFailOp = DkStencilOp(((d >> 11) & 0x7) + 1);
      ds.stencilFrontPassOp = DkStencilOp(((d >> 14) & 0x7) + 1);
      ds.stencilFrontDepthFailOp = DkStencilOp(((d >> 17) & 0x7) + 1);
      ds.stencilFrontCompareOp = DkCompareOp(((d >> 8) & 0x7) + 1);
      if ((d >> 7) & 0x1) {
        ds.stencilBackCompareOp = DkCompareOp(((d >> 20) & 0x7) + 1);
        ds.stencilBackFailOp = DkStencilOp(((d >> 23) & 0x7) + 1);
        ds.stencilBackPassOp = DkStencilOp(((d >> 26) & 0x7) + 1);
        ds.stencilBackDepthFailOp = DkStencilOp(((d >> 29) & 0x7) + 1);
      } else {
        ds.stencilBackCompareOp = ds.stencilFrontCompareOp;
        ds.stencilBackFailOp = ds.stencilFrontFailOp;
        ds.stencilBackPassOp = ds.stencilFrontPassOp;
        ds.stencilBackDepthFailOp = ds.stencilFrontDepthFailOp;
      }
      const uint32_t frente = r[gr::XE_GPU_REG_RB_STENCILREFMASK];
      const uint32_t dorso = ((d >> 7) & 0x1) ? r[gr::XE_GPU_REG_RB_STENCILREFMASK_BF] : frente;
      if (ds.stencilTestEnable && (!g_.valido || frente != g_.stencil[0] || dorso != g_.stencil[1])) {
        // ref in bits 0-7, compare mask in 8-15, write mask in 16-23
        dkCmdBufSetStencil(cmd, DkFace_Front, uint8_t(frente >> 16), uint8_t(frente), uint8_t(frente >> 8));
        dkCmdBufSetStencil(cmd, DkFace_Back, uint8_t(dorso >> 16), uint8_t(dorso), uint8_t(dorso >> 8));
        g_.stencil[0] = frente;
        g_.stencil[1] = dorso;
      }
    }
    if (!g_.valido || !Iguales(ds, g_.profundidad)) {
      dkCmdBufBindDepthStencilState(cmd, &ds);
      g_.profundidad = ds;
    }
  }
  {
    const float mezcla_constante[4] = {Flotante(r[gr::XE_GPU_REG_RB_BLEND_RED]),
                                       Flotante(r[gr::XE_GPU_REG_RB_BLEND_GREEN]),
                                       Flotante(r[gr::XE_GPU_REG_RB_BLEND_BLUE]),
                                       Flotante(r[gr::XE_GPU_REG_RB_BLEND_ALPHA])};
    if (!g_.valido || std::memcmp(mezcla_constante, g_.mezcla_constante, sizeof(mezcla_constante)) != 0) {
      dkCmdBufSetBlendConst(cmd, mezcla_constante[0], mezcla_constante[1], mezcla_constante[2], mezcla_constante[3]);
      std::memcpy(g_.mezcla_constante, mezcla_constante, sizeof(mezcla_constante));
    }
    // No clamp, as Mesa programs it (HowToDeko3d.md, section 6, item 8); deko3d doubles the units like nvc0.
    if (con_sesgo && (!g_.valido || std::memcmp(sesgo, g_.sesgo, sizeof(sesgo)) != 0)) {
      dkCmdBufSetDepthBias(cmd, sesgo[0], 0.0f, sesgo[1]);
      std::memcpy(g_.sesgo, sesgo, sizeof(sesgo));
    }
    if (!g_.valido || reinicio != g_.reinicio) {
      dkCmdBufSetPrimitiveRestart(cmd, reinicio, 0xFFFFFFFFu);
      g_.reinicio = reinicio;
    }
  }
  {
    // A negative height (a flipped target) is a positive one with the clip-space y negated: deko3d computes the
    // viewport rectangle unsigned (HowToDeko3d.md, section 6, item 2).
    const bool volteado = viewport[3] < 0.0f;
    float vp[6];
    std::memcpy(vp, viewport, sizeof(vp));
    if (volteado) {
      vp[1] = viewport[1] + viewport[3];
      vp[3] = -viewport[3];
    }
    if (!g_.valido || std::memcmp(vp, g_.viewport, sizeof(vp)) != 0) {
      const DkViewport v = {vp[0], vp[1], vp[2], vp[3], vp[4], vp[5]};
      dkCmdBufSetViewports(cmd, 0, &v, 1);
      std::memcpy(g_.viewport, vp, sizeof(vp));
    }
    if (!g_.valido || volteado != g_.volteado) {
      const DkViewportSwizzle sw = {DkSwizzle_PositiveX, volteado ? DkSwizzle_NegativeY : DkSwizzle_PositiveY,
                                    DkSwizzle_PositiveZ, DkSwizzle_PositiveW};
      dkCmdBufSetViewportSwizzles(cmd, 0, &sw, 1);
      g_.volteado = volteado;
    }
    if (!g_.valido || !Iguales(tijera, g_.tijera)) {
      dkCmdBufSetScissors(cmd, 0, &tijera, 1);
      g_.tijera = tijera;
    }
  }
  if (!g_.valido || entrada_dibujo != g_.entrada) {
    dkCmdBufBindVtxAttribState(cmd, entrada_dibujo->atributos.data(), entrada_dibujo->n_atributos);
    dkCmdBufBindVtxBufferState(cmd, entrada_dibujo->estado_bufers.data(), uint32_t(entrada_dibujo->enlaces.size()));
    g_.entrada = entrada_dibujo;
  }
  if (n_texturas && (!g_.valido || n_texturas > g_.n_texturas ||
                     std::memcmp(texturas.data(), g_.texturas.data(), n_texturas * sizeof(DkResHandle)) != 0)) {
    dkCmdBufBindTextures(cmd, DkStage_Fragment, 0, texturas.data(), n_texturas);
    std::copy(texturas.begin(), texturas.begin() + n_texturas, g_.texturas.begin());
    g_.n_texturas = std::max(g_.n_texturas, n_texturas);
  }
  g_.valido = true;

  // --- Uploads: vertices, indices and constants (the space was checked above: this slot)
  cortar_etapa(2);
  std::array<DkBufExtents, 16> bufers{};
  for (size_t b = 0; b < entrada_dibujo->enlaces.size(); ++b) {
    const Origen& origen = origenes[b];
    const uint32_t bytes_ext = origen.bytes + 16;
    // Expanded RectangleList streams are temporary buffers: the same address can later hold other rectangles'
    // vertices, so they take no part in the address-keyed dedupe or the geometry store.
    // Small scratch streams (<= 512 B, such as DrawPrimitiveUP full-screen post-process quads) are also uploaded
    // fresh every draw so reused guest scratch addresses cannot alias an earlier 3-corner RectangleList buffer.
    const bool expandido = rectangulo_expandido[b] || origen.bytes <= 512;
    // Kept from an earlier frame with the same content (or kept now, the second time it is seen unchanged).
    if (!expandido && geometria_.activo()) {
      const deko::AlmacenGeometria::Resultado en_almacen = geometria_.Buscar(
          origen.datos, origen.bytes, uint64_t(origen.orden), bytes_ext, [&](uint8_t* destino, uint32_t&, uint32_t&) {
            CopiarVertices(TrabajoCopia{origen.datos, destino, origen.bytes / 4, origen.orden});
            std::memset(destino + origen.bytes, 0, 16);
          });
      if (en_almacen.gpu) {
        geometria_.Usar(en_almacen.entrada, trabajo_);
        bufers[b] = {en_almacen.gpu, bytes_ext};
        continue;
      }
    }
    // The same guest range in the same order already copied in this work slot: bound again, not copied.
    uint64_t direccion = 0;
    if (!expandido) {
      direccion = uint64_t(reinterpret_cast<uintptr_t>(origen.datos));
      uint64_t ya = 0;
      if (dedupe_.Buscar(direccion, origen.bytes, uint32_t(origen.orden), ya)) {
        bufers[b] = {DkGpuAddr(ya), bytes_ext};
        continue;
      }
    }
    const deko::Subida s = nucleo_.Reservar(bytes_ext, 16);
    if (!s) {
      return Rechazar(13, "sin sitio en el anillo de subida");
    }
    CopiarVertices(TrabajoCopia{origen.datos, s.cpu, origen.bytes / 4, origen.orden});
    std::memset(s.cpu + origen.bytes, 0, 16);
    if (!expandido) {
      dedupe_.Anotar(direccion, origen.bytes, uint32_t(origen.orden), uint64_t(s.gpu));
    }
    bufers[b] = {s.gpu, bytes_ext};
  }
  // One call per buffer. deko3d 0.5.0's dkCmdBufBindVtxBuffers reserves 5 words per buffer and writes 6: with n
  // buffers near the end of a command memory piece, up to n - 1 words land in the next piece, the next command
  // overwrites them and the GPU reads that command's header as data (the console's GPU method error of 2026-10-09,
  // HowToDeko3d.md, section 6, item 17). With one buffer, the 5 reserved words leave room for the sixth.
  for (size_t b = 0; b < entrada_dibujo->enlaces.size(); ++b) {
    dkCmdBufBindVtxBuffers(cmd, uint32_t(b), &bufers[b], 1);
  }
  cortar_etapa(3);
  DkGpuAddr dir_indices = 0;
  if (con_indices) {
    if (indices_almacen.gpu) {
      geometria_.Usar(indices_almacen.entrada, trabajo_);
      dir_indices = indices_almacen.gpu;
    } else {
      const deko::Subida s = nucleo_.Reservar(bytes_indices, 16);
      if (!s) {
        return Rechazar(13, "sin sitio en el anillo de subida");
      }
      uint32_t minimo, maximo;
      if (indices_de_16) {
        IndicesDe16<true>(indices_datos, n_indices, reinterpret_cast<uint16_t*>(s.cpu),
                          indices_orden == xenos::Endian::k8in16, minimo, maximo);
      } else {
        IndicesDe32<true>(indices_datos, n_indices, indices32, indices_orden, reinicio, indice_reinicio, desplazamiento,
                          reinterpret_cast<uint32_t*>(s.cpu), minimo, maximo);
      }
      dir_indices = s.gpu;
      if (p.vs && (p.vs->huella == 0x500CA3FFB999191Eull || p.vs->huella == 0x507C42CA1EDA52B7ull) &&
          n_indices == 6 && origenes[0].bytes >= 32) {
        static uint32_t v260_qdump = 0;
        if (v260_qdump < 6) {
          ++v260_qdump;
          uint32_t idx6[6] = {};
          uint32_t dmin = 0, dmax = 0;
          if (indices_de_16) {
            uint16_t tmp16[6] = {};
            IndicesDe16<true>(indices_datos, 6, tmp16, indices_orden == xenos::Endian::k8in16, dmin, dmax);
            for (uint32_t qi = 0; qi < 6; ++qi) idx6[qi] = tmp16[qi];
          } else {
            IndicesDe32<true>(indices_datos, 6, indices32, indices_orden, reinicio, indice_reinicio, desplazamiento,
                              idx6, dmin, dmax);
          }
          float xy8[8] = {};
          for (uint32_t qv = 0; qv < 8; ++qv) {
            uint32_t wq;
            std::memcpy(&wq, origenes[0].datos + qv * 4, 4);
            xy8[qv] = Flotante(xenos::GpuSwap(wq, origenes[0].orden));
          }
          REXLOG_INFO("[v260] quad dump VS {:016X}: idx=[{},{},{}, {},{},{}] "
                      "v0=({:.3f},{:.3f}) v1=({:.3f},{:.3f}) v2=({:.3f},{:.3f}) v3=({:.3f},{:.3f}) "
                      "attr0=(sz={},ty={},off={},remap={:03X}) idx_ord={}->{} vtx_ord={} clip={:08X} vte={:08X} "
                      "vp=({:.1f},{:.1f},{:.1f},{:.1f}) "
                      "ndc=({:.4f},{:.4f},{:.4f},{:.4f})",
                      p.vs->huella, idx6[0], idx6[1], idx6[2], idx6[3], idx6[4], idx6[5],
                      xy8[0], xy8[1], xy8[2], xy8[3], xy8[4], xy8[5], xy8[6], xy8[7],
                      uint32_t(entrada_dibujo->atributos[0].size), uint32_t(entrada_dibujo->atributos[0].type),
                      uint32_t(entrada_dibujo->atributos[0].offset), entrada_dibujo->remapeos[0],
                      uint32_t((r[gr::XE_GPU_REG_VGT_DMA_SIZE] >> 30) & 3u), uint32_t(indices_orden),
                      uint32_t(origenes[0].orden),
                      r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL], vte,
                      viewport[0], viewport[1], viewport[2], viewport[3],
                      ndc[0], ndc[1], ndc[2], ndc[3]);
        }
      }
    }
    dkCmdBufBindIdxBuffer(cmd, indices_de_16 ? DkIdxFormat_Uint16 : DkIdxFormat_Uint32, dir_indices);
  }
  cortar_etapa(4);
  static const bool por_diferencias = REXCVAR_GET(nfsmw_dk_constantes_por_diferencias);
  if (por_diferencias && !es_cielo) {
    constexpr uint32_t kBloqueCompartidas = 512;  // dkCmdBufPushConstants wants the block size in 256-byte steps
    if (bloques_trabajo_ != trabajo_) {
      // A new work: the blocks start as the registers are now (the GPU has not started this work: CPU writes).
      const deko::Subida v = nucleo_.Reservar(kUboBytesVs, DK_UNIFORM_BUF_ALIGNMENT);
      const deko::Subida f = nucleo_.Reservar(kUboBytesPs, DK_UNIFORM_BUF_ALIGNMENT);
      const deko::Subida c = nucleo_.Reservar(kBloqueCompartidas, DK_UNIFORM_BUF_ALIGNMENT);
      if (!v || !f || !c) {
        return Rechazar(13, "sin sitio en el anillo de subida");
      }
      std::memcpy(v.cpu, r + kRegConstantesVs, kUboBytesVs);
      std::memcpy(sombra_vs_.data(), r + kRegConstantesVs, kUboBytesVs);
      std::memcpy(f.cpu, r + kRegConstantesPs, kUboBytesPs);
      std::memcpy(sombra_ps_.data(), r + kRegConstantesPs, kUboBytesPs);
      std::memcpy(c.cpu, compartidas, sizeof(compartidas));
      std::memcpy(sombra_compartidas_.data(), compartidas, sizeof(compartidas));
      bloque_vs_ = v.gpu;
      bloque_ps_ = f.gpu;
      bloque_compartidas_ = c.gpu;
      bloques_trabajo_ = trabajo_;
      bloque_vs_generacion_ = p.generacion_constantes_vs;
      bloque_ps_generacion_ = p.generacion_constantes_ps;
      bloque_vs_cubierto_ = kUboBytesVs;
      bloque_ps_cubierto_ = kUboBytesPs;
    } else {
      // What changed since what was pushed, within what this draw's shaders read.
      if (bloque_vs_generacion_ != p.generacion_constantes_vs) {
        bloque_vs_generacion_ = p.generacion_constantes_vs;
        bloque_vs_cubierto_ = 0;
      }
      if (bytes_vs > bloque_vs_cubierto_) {
        registros_empujados_ += EmpujarDiferencias(cmd, bloque_vs_, kUboBytesVs, r + kRegConstantesVs,
                                                   sombra_vs_.data(), bloque_vs_cubierto_, bytes_vs, empujes_);
        bloque_vs_cubierto_ = bytes_vs;
      }
      if (ps) {
        if (bloque_ps_generacion_ != p.generacion_constantes_ps) {
          bloque_ps_generacion_ = p.generacion_constantes_ps;
          bloque_ps_cubierto_ = 0;
        }
        if (bytes_ps > bloque_ps_cubierto_) {
          registros_empujados_ += EmpujarDiferencias(cmd, bloque_ps_, kUboBytesPs, r + kRegConstantesPs,
                                                     sombra_ps_.data(), bloque_ps_cubierto_, bytes_ps, empujes_);
          bloque_ps_cubierto_ = bytes_ps;
        }
      }
      registros_empujados_ += EmpujarDiferencias(cmd, bloque_compartidas_, kBloqueCompartidas, compartidas,
                                                 sombra_compartidas_.data(), 0, sizeof(compartidas), empujes_);
    }
    if (bloque_vs_ != g_.ubo[0]) {
      dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 0, bloque_vs_, kUboBytesVs);
      g_.ubo[0] = bloque_vs_;
    }
    if (ps && bloque_ps_ != g_.ubo[1]) {
      dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 1, bloque_ps_, kUboBytesPs);
      g_.ubo[1] = bloque_ps_;
    }
    if (bloque_compartidas_ != g_.ubo[2]) {
      dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 2, bloque_compartidas_, kBloqueCompartidas);
      dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 2, bloque_compartidas_, kBloqueCompartidas);
      g_.ubo[2] = bloque_compartidas_;
    }
  } else {
  // Only the registers each shader reads (EntradaShader::constantes_bytes); the copy is reused while their
  // generation and the slot are the same and it covers what this shader needs. The deferred sky always gets its own
  // copies (they stay as they are until it is replayed).
  if (constantes_trabajo_ != trabajo_ || es_cielo) {
    constantes_trabajo_ = trabajo_;
    constantes_vs_generacion_ = constantes_ps_generacion_ = UINT64_MAX;
  }
  if (constantes_vs_generacion_ != p.generacion_constantes_vs || bytes_vs > constantes_vs_bytes_) {
    const deko::Subida s = nucleo_.Reservar(std::max(bytes_vs, kUboBytesVs), DK_UNIFORM_BUF_ALIGNMENT);
    if (!s) {
      return Rechazar(13, "sin sitio en el anillo de subida");
    }
    std::memcpy(s.cpu, r + kRegConstantesVs, bytes_vs);
    constantes_vs_gpu_ = s.gpu;
    constantes_vs_generacion_ = p.generacion_constantes_vs;
    constantes_vs_bytes_ = bytes_vs;
  }
  if (ps && (constantes_ps_generacion_ != p.generacion_constantes_ps || bytes_ps > constantes_ps_bytes_)) {
    const deko::Subida s = nucleo_.Reservar(std::max(bytes_ps, kUboBytesPs), DK_UNIFORM_BUF_ALIGNMENT);
    if (!s) {
      return Rechazar(13, "sin sitio en el anillo de subida");
    }
    std::memcpy(s.cpu, r + kRegConstantesPs, bytes_ps);
    constantes_ps_gpu_ = s.gpu;
    constantes_ps_generacion_ = p.generacion_constantes_ps;
    constantes_ps_bytes_ = bytes_ps;
  }
  if (compartidas_trabajo_ != trabajo_ || es_cielo ||
      std::memcmp(compartidas, compartidas_previas_, sizeof(compartidas)) != 0) {
    const deko::Subida s = nucleo_.Reservar(kUboBytesCompartidas, DK_UNIFORM_BUF_ALIGNMENT);
    if (!s) {
      return Rechazar(13, "sin sitio en el anillo de subida");
    }
    std::memcpy(s.cpu, compartidas, sizeof(compartidas));
    std::memcpy(compartidas_previas_, compartidas, sizeof(compartidas));
    compartidas_gpu_ = s.gpu;
    compartidas_trabajo_ = trabajo_;
  }
  if (constantes_vs_gpu_ != g_.ubo[0]) {
    dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 0, constantes_vs_gpu_, kUboBytesVs);
    g_.ubo[0] = constantes_vs_gpu_;
  }
  if (ps && constantes_ps_gpu_ != g_.ubo[1]) {
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 1, constantes_ps_gpu_, kUboBytesPs);
    g_.ubo[1] = constantes_ps_gpu_;
  }
  if (compartidas_gpu_ != g_.ubo[2]) {
    dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 2, compartidas_gpu_, kUboBytesCompartidas);
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 2, compartidas_gpu_, kUboBytesCompartidas);
    g_.ubo[2] = compartidas_gpu_;
  }
  }

  // --- The draw
  if (es_cielo) {
    // Deferred: its state is what g_ holds now; its buffers stay in this slot's ring until the work is submitted, and
    // the work is not closed with it pending (CerrarTrabajo emits it).
    cielo_.estado = g_;
    cielo_.bufers = bufers;
    cielo_.n_bufers = uint32_t(entrada_dibujo->enlaces.size());
    cielo_.con_indices = con_indices;
    cielo_.indices_de_16 = indices_de_16;
    cielo_.indices = dir_indices;
    cielo_.primitiva = primitiva;
    cielo_.n_indices = n_indices;
    cielo_.vmin = vmin;
    cielo_.cuenta = cuenta;
    cielo_pendiente_ = true;
    ++cielo_aplazados_;
  } else {
    // A profiled frame (nfsmw_dk_perfil_gpu_s): a timestamp before and after the draw, 32 bytes per draw.
    const bool marcar = perfilando_ && perfil_marcas_.size() < kMarcasPerfil;
    // The repeat test: the first draw of a pass, when drawing it again changes nothing, is drawn and timed twice. A
    // second time much faster than the first means the first paid for something else (a flush, a wait), not for
    // its pixels.
    const bool repetir = marcar && repetible && dibujos_en_pase_ == 0 && perfil_marcas_.size() + 5 < kMarcasPerfil;
    // nfsmw_dk_perfil_variantes: a full-screen textured draw of that kind is also drawn, before its real second copy
    // (the last one decides the image), with sampler 0 (bilinear, clamped, base level) on every texture (2), with the
    // empty 1x1 textures (3), and writing only target 0 (4): which part of its cost is the sampling, the texture
    // reads or the outputs.
    const uint32_t elementos = con_indices ? n_indices : cuenta;
    const bool es_pase_3c2 = claves[0] && (((claves[0] >> 24) & 0xFFF) == 0x3C2) &&
                              (((claves[0] >> 16) & 0xF) == 3) && pitch == 1040;
    const bool probe_3c2 = debug_probe_120 && es_pase_3c2;
    const bool probe_depthonly = debug_probe_120 && !claves[0] && claves[4] &&
                                 (((claves[4] >> 24) & 0xFFF) == 0) && (((claves[4] >> 16) & 0x1) == 1) &&
                                 pitch == 1040 && mascaras == 0;
    if (probe_depthonly && dibujos_en_pase_ == 0) {
      REXLOG_INFO("T3DOTM frame {} depth1040 first draw: mask {:04X} viewport {}x{} scissor {}x{} zrange {:.4f}..{:.4f} "
                  "bias {:.4f},{:.4f} clip {:08X} depth {:08X}",
                  fotograma_, mascaras, uint32_t(std::abs(viewport[2])), uint32_t(std::abs(viewport[3])),
                  tijera.width, tijera.height, viewport[4], viewport[5], sesgo[0], sesgo[1],
                  r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL], control_profundidad);
    }
    if (debug_probe_120 && dibujos_en_pase_ == 0) {
      // v85: first draw of every pass on probe frames, to identify the post-process shaders (and their gamma masks)
      // between 3C2 and the final image where the frame 3240/3360 white wedge appears.
      REXLOG_INFO("T3DOTM frame {} trace pass draw0: C0 {:03X}f{} pitch {} mask {:04X} VS {:016X} PS {:016X} "
                  "elements {} ntex {} gamma {:08X}/{:08X} biased {:08X}/{:08X} vp {}x{} sc {}x{} depth {:08X} blend0 {:08X}",
                  fotograma_, uint32_t((claves[0] >> 24) & 0xFFF), uint32_t((claves[0] >> 16) & 0xF), pitch,
                  mascaras, p.vs->huella, p.ps ? p.ps->huella : 0, elementos, n_texturas, gamma_masks[0],
                  gamma_masks[1], biased_masks[0], biased_masks[1], uint32_t(std::abs(viewport[2])),
                  uint32_t(std::abs(viewport[3])), tijera.width, tijera.height, control_profundidad,
                  r[gr::XE_GPU_REG_RB_BLENDCONTROL0]);
    }
    if (debug_probe_120 && dibujos_en_pase_ == 0) {
      const uint32_t c0base = uint32_t((claves[0] >> 24) & 0xFFF);
      const uint32_t c0fmt = uint32_t((claves[0] >> 16) & 0xF);
      if ((c0base == 0x1E1 && c0fmt == 12) || (c0base == 0x3D5 && c0fmt == 2)) {
        // v89: the 1E1f12 bright-pass output is the first target that freezes at the wedge (frame 4440 of the v88
        // log); log its UBO so the discard condition / exposure path can be compared with the frame before.
        float vf[256 * 4];
        std::memcpy(vf, &r[kRegConstantesPs], sizeof(vf));
        std::string linea = fmt::format(
            "T3DOTM frame {} postps: C0 {:03X}f{} VS {:016X} PS {:016X} ntex {} tex0 {}x{} fmt {} sampler {} "
            "gamma {:08X}/{:08X} biased {:08X}/{:08X} spec {:08X}",
            fotograma_, c0base, c0fmt, p.vs->huella, p.ps ? p.ps->huella : 0, n_texturas, tex0_ancho, tex0_alto,
            tex0_formato, tex0_sampler, gamma_masks[0], gamma_masks[1], biased_masks[0], biased_masks[1],
            especializacion);
        for (uint32_t s = 0; s < 16; ++s) {
          if (probe_sam_ancho[s]) {
            linea += fmt::format(" S{}={}x{}f{}e{}", s, probe_sam_ancho[s], probe_sam_alto[s], probe_sam_formato[s],
                                 probe_sam_exp[s]);
          }
        }
        for (uint32_t i = 0; i < 9; ++i) {
          linea += fmt::format(" v{}[{:.6g},{:.6g},{:.6g},{:.6g}]", i, vf[i * 4], vf[i * 4 + 1], vf[i * 4 + 2],
                               vf[i * 4 + 3]);
        }
        for (uint32_t i = 253; i <= 255; ++i) {
          linea += fmt::format(" v{}[{:.6g},{:.6g},{:.6g},{:.6g}]", i, vf[i * 4], vf[i * 4 + 1], vf[i * 4 + 2],
                               vf[i * 4 + 3]);
        }
        REXLOG_INFO("{}", linea);
      }
    }
    const bool variantes = repetir && n_texturas && elementos <= 6 && REXCVAR_GET(nfsmw_dk_perfil_variantes);
    uint32_t veces[5] = {0, 1};
    uint32_t n_veces = repetir ? 2 : 1;
    if (variantes) {
      n_veces = 0;
      veces[n_veces++] = 0;
      veces[n_veces++] = 2;
      veces[n_veces++] = 3;
      if (mascaras & 0xFFF0) {
        veces[n_veces++] = 4;
      }
      veces[n_veces++] = 1;
    }
    // nfsmw_dk_perfil_barrera: the first draw of each pass (and every copy of the tests) is timed after the GPU has
    // finished everything before it, so no earlier work (a copy, a clear, a wait) is counted as the draw's.
    const bool barrera = marcar && (dibujos_en_pase_ == 0) && REXCVAR_GET(nfsmw_dk_perfil_barrera);
    for (uint32_t k = 0; k < n_veces; ++k) {
      const uint32_t vez = veces[k];
      const DkGpuAddr marca_vez = perfil_gpu_ + DkGpuAddr(perfil_marcas_.size()) * 32;
      if (vez == 2 || vez == 3) {
        std::array<DkResHandle, 32> otras = texturas;
        for (uint32_t t = 0; t < n_texturas; ++t) {
          otras[t] = vez == 2 ? (otras[t] & 0xFFFFF) : dkMakeTextureHandle(0, 0);
        }
        if (vez == 3 && ps) {
          for (const SamplerShader& sampler : ps->samplers) {
            if (sampler.registro < 16) {
              otras[sampler.registro] = dkMakeTextureHandle(VaciaDe(sampler.tipo), 0);
            }
          }
        }
        dkCmdBufBindTextures(cmd, DkStage_Fragment, 0, otras.data(), n_texturas);
      } else if (vez == 4) {
        DkColorWriteState solo0 = g_.mascaras;
        dkColorWriteStateSetMask(&solo0, 1, 0);
        dkColorWriteStateSetMask(&solo0, 2, 0);
        dkColorWriteStateSetMask(&solo0, 3, 0);
        dkCmdBufBindColorWriteState(cmd, &solo0);
      }
      if (marcar) {
        if (barrera) {
          dkCmdBufBarrier(cmd, DkBarrier_Full, 0);
        }
        dkCmdBufReportCounter(cmd, DkCounter_Timestamp, marca_vez);
      }
      const bool probe_quad_composicion = probe_3c2 && p.vs->huella == 0x9E8EF3FE4A44C308ull &&
                                          p.ps && p.ps->huella == 0xA4599BE9C5E24809ull;
      // v197: a diagnostic probe must not change the guest image. The old v81 probe_skip_small
      // suppressed these two 3C2 draws on every 120-frame sample. PS A4599BE9C5E24809 is not a
      // no-op: its HLSL reads S0 and S1 and writes non-constant RGB; PS 453AC116E03EB5AE samples
      // a texture as well. The resulting saved 3C2/FINAL captures therefore omitted real scene
      // layers and falsely reported an all-black target. Keep the samples, but always execute them.
      const bool probe_skip_small = false;
      if ((probe_3c2 || probe_depthonly) && k + 1 == n_veces && !probe_pase_activo_ && !probe_skip_small &&
          !probe_quad_composicion) {
        if (probe_.BeginDraw(nucleo_, fotograma_, p.vs->huella, p.ps ? p.ps->huella : 0, elementos,
                             r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL], control_profundidad)) {
          probe_pase_activo_ = probe_3c2 ? 1u : 2u;
          REXLOG_INFO("T3DOTM frame {} {} pass-counter begin: mask {:04X} viewport {}x{} scissor {}x{} zrange "
                      "{:.4f}..{:.4f} bias {:.4f},{:.4f} clip {:08X} depth {:08X}",
                      fotograma_, probe_3c2 ? "3C2" : "depth1040", mascaras, uint32_t(std::abs(viewport[2])),
                      uint32_t(std::abs(viewport[3])), tijera.width, tijera.height, viewport[4], viewport[5],
                      sesgo[0], sesgo[1], r[gr::XE_GPU_REG_PA_CL_CLIP_CNTL], control_profundidad);
          if (probe_3c2) {
            auto fconst = [&](uint32_t reg) {
              float v = 0.0f;
              std::memcpy(&v, &r[reg], sizeof(v));
              return v;
            };
            REXLOG_INFO("T3DOTM frame {} 3C2 first draw: index {} ntex {} tex0 {}x{} fmt {} sampler {} "
                        "PSconst v4 {:.5g} v5 ({:.5g},{:.5g},{:.5g}) v6 ({:.5g},{:.5g},{:.5g}) v255 {:.5g} "
                        "blend0 {:08X} colorcontrol {:08X}",
                        fotograma_, dibujos_en_pase_, n_texturas, tex0_ancho, tex0_alto, tex0_formato, tex0_sampler,
                        fconst(kRegConstantesPs + 16), fconst(kRegConstantesPs + 20), fconst(kRegConstantesPs + 21),
                        fconst(kRegConstantesPs + 22), fconst(kRegConstantesPs + 24), fconst(kRegConstantesPs + 25),
                        fconst(kRegConstantesPs + 26), fconst(kRegConstantesPs + 255 * 4),
                        r[gr::XE_GPU_REG_RB_BLENDCONTROL0], r[gr::XE_GPU_REG_RB_COLORCONTROL]);
          }
        }
      }
      if (probe_3c2) {
        REXLOG_INFO("T3DOTM frame {} 3C2 draw {}: VS {:016X} PS {:016X} elements {}", fotograma_, dibujos_en_pase_,
                    p.vs->huella, p.ps ? p.ps->huella : 0, elementos);
        if (dibujos_en_pase_ == 0) {
          REXLOG_INFO("T3DOTM frame {} 3C2 gamma masks: w124 {:08X} w125 {:08X} spec {:08X}", fotograma_,
                      gamma_masks[0], gamma_masks[1], especializacion);
        }
      }
      if (fotograma_ != 0 && (fotograma_ % 120) == 0 && probe_3c2 && elementos <= 20) {
        auto fconst = [&](uint32_t reg) {
          float v = 0.0f;
          std::memcpy(&v, &r[reg], sizeof(v));
          return v;
        };
        REXLOG_INFO("T3DOTM frame {} 3C2 small draw {}: VS {:016X} PS {:016X} elements {} viewport {}x{} scissor {}x{} "
                    "ntex {} tex0 {}x{} fmt {} v3 {:.5g} v4 {:.5g} v5 {:.5g},{:.5g},{:.5g} v6 {:.5g},{:.5g},{:.5g} "
                    "v7 {:.5g},{:.5g},{:.5g} v255 {:.5g} skip {} blend0 {:08X} cc {:08X}",
                    fotograma_, dibujos_en_pase_, p.vs->huella, p.ps ? p.ps->huella : 0, elementos,
                    uint32_t(std::abs(viewport[2])), uint32_t(std::abs(viewport[3])), tijera.width, tijera.height,
                    n_texturas, tex0_ancho, tex0_alto, tex0_formato, fconst(kRegConstantesPs + 12),
                    fconst(kRegConstantesPs + 16), fconst(kRegConstantesPs + 20), fconst(kRegConstantesPs + 21),
                    fconst(kRegConstantesPs + 22), fconst(kRegConstantesPs + 24), fconst(kRegConstantesPs + 25),
                    fconst(kRegConstantesPs + 26), fconst(kRegConstantesPs + 28), fconst(kRegConstantesPs + 29),
                    fconst(kRegConstantesPs + 30), fconst(kRegConstantesPs + 255 * 4), probe_skip_small,
                    r[gr::XE_GPU_REG_RB_BLENDCONTROL0], r[gr::XE_GPU_REG_RB_COLORCONTROL]);
      }
      if (probe_3c2 && !probe_skip_small && p.ps) {
        static uint64_t visto_en_frame = ~0ull;
        static uint64_t vistos_vs[128] = {};
        static uint64_t vistos_ps[128] = {};
        static uint32_t n_vistos = 0;
        if (visto_en_frame != fotograma_) {
          visto_en_frame = fotograma_;
          n_vistos = 0;
        }
        bool visto = false;
        for (uint32_t z = 0; z < n_vistos; ++z) {
          if (vistos_vs[z] == p.vs->huella && vistos_ps[z] == p.ps->huella) {
            visto = true;
            break;
          }
        }
        if (!visto && n_vistos < 128) {
          vistos_vs[n_vistos] = p.vs->huella;
          vistos_ps[n_vistos] = p.ps->huella;
          ++n_vistos;
          auto fc = [&](uint32_t reg) {
            float v = 0.0f;
            std::memcpy(&v, &r[reg], sizeof(v));
            return v;
          };
          // v80 read reg+0 then added +1/+2/+3 to the VALUE, so only the first component was real. v81 reads the
          // four components propertly (vX (x,y,z,w)).
          char estado[1200];
          size_t escrito = 0;
          static constexpr uint32_t keVectores[] = {3, 4, 5, 6, 7, 8, 13, 14, 253, 254, 255};
          for (uint32_t vec : keVectores) {
            if (escrito + 80 >= sizeof(estado)) {
              break;
            }
            const int n = std::snprintf(estado + escrito, sizeof(estado) - escrito,
                                        "v%u (%.4g,%.4g,%.4g,%.4g) ", vec,
                                        fc(kRegConstantesPs + vec * 4 + 0), fc(kRegConstantesPs + vec * 4 + 1),
                                        fc(kRegConstantesPs + vec * 4 + 2), fc(kRegConstantesPs + vec * 4 + 3));
            if (n <= 0) {
              break;
            }
            escrito += size_t(n);
          }
          REXLOG_INFO("T3DOTM frame {} 3C2 pair state {}: VS {:016X} PS {:016X} e {} ntex {} tex0 {}x{} fmt {} "
                      "blend0 {:08X} cc {:08X} {}", fotograma_, dibujos_en_pase_, p.vs->huella, p.ps->huella,
                      elementos, n_texturas, tex0_ancho, tex0_alto, tex0_formato,
                      r[gr::XE_GPU_REG_RB_BLENDCONTROL0], r[gr::XE_GPU_REG_RB_COLORCONTROL], estado);
        }
      }
      const bool target_45a =
          ((r[gr::XE_GPU_REG_RB_COLOR_INFO] & 0xFFFu) == 0x45Au) &&
          ((r[gr::XE_GPU_REG_RB_COLOR_MASK] & 0xFu) != 0);
      if (ps && ps->huella == 0x6D587825F2C1B05Cull && target_45a) {
        // v234: the earlier v233 clear ran before EmpezarPase rebound the 45A target.
        // Clear only here, immediately before the actual 45A lighting draw submission.
        if (REXCVAR_GET(nfsmw_dk_diag_45a_clear_white)) {
          static uint64_t v234_ultimo_clear = 0;
          if (v234_ultimo_clear != fotograma_) {
            v234_ultimo_clear = fotograma_;
            dkCmdBufClearColorFloat(cmd, 0, DkColorMask_RGBA, 1.0f, 1.0f, 1.0f, 1.0f);
            REXLOG_INFO("T3DOTM frame {} v234 45A clear-white at draw submission", fotograma_);
          }
        }
        if (debug_probe_120) {
          static uint64_t v234_ultimo_probe = 0;
          if (v234_ultimo_probe != fotograma_) {
            auto it45a = destinos_.find((uint64_t(0x45A) << 20) | 560u);
            if (it45a != destinos_.end()) {
              v234_ultimo_probe = fotograma_;
              auto cmd45a = nucleo_.comandos();
              dkCmdBufBarrier(cmd45a, DkBarrier_Full, DkInvalidateFlags_Image);
              probe_.Record(nucleo_, "R45Aprelight", it45a->second.imagen, it45a->second.formato, 0, 0, 520, 296);
              dkCmdBufBarrier(cmd45a, DkBarrier_Full, DkInvalidateFlags_Image);
            }
          }
        }
      }
      if (!probe_skip_small) {
        if (con_indices) {
          dkCmdBufDrawIndexed(cmd, primitiva, n_indices, 1, 0, -int32_t(vmin), 0);
        } else {
          dkCmdBufDraw(cmd, primitiva, cuenta, 1, 0, 0);
        }
        if (oclusion_activa_.valida && oclusion_activa_.trabajo == trabajo_) {
          ++oclusion_activa_.dibujos;
        }
      }
      if (probe_3c2 && !probe_skip_small) {
        const uint32_t indice = dibujos_en_pase_;
        // v82: the v81 trace showed the centre going 64 -> 6 -> 0 between draws 75 and 125 (world material draws).
        // Sample after every draw in the 60-150 range, plus a right-edge strip at 100/125 (the area the user
        // reports as normal), so the exact covering draw and whether the right strip is still intact are visible.
        if (indice == 2 || indice == 10 || (indice >= 25 && indice <= 400 && (indice % 25) == 0) ||
            (indice >= 60 && indice <= 150)) {
          if (auto it = destinos_.find((uint64_t(0x3C2) << 20) | (uint64_t(3) << 16) | pitch);
              it != destinos_.end()) {
            const ImagenDk& img = it->second;
            if (probe_.WantsSample(fotograma_, img.formato, img.ancho, img.alto)) {
              char label[48];
              std::snprintf(label, sizeof(label), "3C2@%u", indice);
              auto cc = nucleo_.comandos();
              dkCmdBufBarrier(cc, DkBarrier_Full, DkInvalidateFlags_Image);
              probe_.Record(nucleo_, label, img.imagen, img.formato, 0, 0, img.ancho, img.alto);
              dkCmdBufBarrier(cc, DkBarrier_Full, DkInvalidateFlags_Image);
              if (indice == 100 || indice == 125) {
                if (probe_.WantsSample(fotograma_, img.formato, img.ancho, img.alto)) {
                  std::snprintf(label, sizeof(label), "3C2R@%u", indice);
                  probe_.Record(nucleo_, label, img.imagen, img.formato, 930, 0, img.ancho - 930, img.alto);
                }
              }
            }
          }
        }
      }
      if (marcar) {
        dkCmdBufReportCounter(cmd, DkCounter_Timestamp, marca_vez + 16);
        perfil_marcas_.push_back({vs, fs, g_.pase_serie, categoria_pase_, g_.pase_ancho, g_.pase_alto, claves[0],
                                  claves[4], elementos, std::abs(viewport[2]), std::abs(viewport[3]), tijera.width,
                                  tijera.height, mascaras, control_profundidad, tex0_ancho, tex0_alto, tex0_formato,
                                  tex0_sampler, n_texturas, vez});
        perfil_trabajo_ = trabajo_;
      }
      if (vez == 2 || vez == 3) {
        dkCmdBufBindTextures(cmd, DkStage_Fragment, 0, texturas.data(), n_texturas);
      } else if (vez == 4) {
        dkCmdBufBindColorWriteState(cmd, &g_.mascaras);
      }
    }
    // The first variant draw of a shader: its pixel constants 0-16 once (the downsample's tap offsets).
    if (variantes && ps && constantes_registradas_.insert(fs).second) {
      std::string c;
      for (uint32_t i = 0; i < 17; ++i) {
        float v[4];
        std::memcpy(v, r + kRegConstantesPs + i * 4, sizeof(v));
        c += fmt::format(" c{}=({:.5g},{:.5g},{:.5g},{:.5g})", i, v[0], v[1], v[2], v[3]);
      }
      REXLOG_INFO("[deko3d] perfil GPU: constantes del PS n{} en su primera prueba de variantes:{}", ps->numero, c);
    }
    ++dibujos_en_pase_;
  }
  ++dibujados_;
  cortar_etapa(5);
  ns_grabando_ += deko::AhoraNs() - inicio_ns - (nucleo_.NsEsperandoValla() - espera_inicio_ns);
  return true;
}

}  // namespace rex::x360
