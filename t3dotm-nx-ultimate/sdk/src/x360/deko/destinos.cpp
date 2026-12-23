// nfsmw - deko3d renderer: frames and work slots, render targets, copies (resolve and clear), the output pass with
// the game's gamma ramp, the DKSH cache file and the statistics. See nfsmw_dk_render.h.

#include <rex/x360/deko/destinos.h>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/graphics/registers.h>
#include <rex/graphics/xenos.h>
#include <rex/logging.h>
#include <rex/memory/utils.h>
#include <rex/ui/presenter.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

#include <rex/ui/deko3d/compilador.h>
#include <rex/ui/deko3d/presentador.h>
#include <rex/x360/deko/render.h>
#include <rex/x360/xenos.h>

// Settings of the renderer that the game hooks also read (nfsmw_nativo_ganchos.cpp). The Vulkan build defines them
// in nfsmw_nativo_dibujos.cpp, which this build leaves out: same names, types and defaults.
REXCVAR_DEFINE_BOOL(nfsmw_nativo_ps_solo_alfa, true, "NFSMW",
                    "Renderizador nativo: en las pasadas sin destino de color, el pixel shader sin las escrituras "
                    "de color (queda la prueba de alfa)");
REXCVAR_DEFINE_INT32(nfsmw_nativo_ps_solo_alfa_alternar_s, 0, "NFSMW",
                     "Renderizador nativo (prueba): con N > 0 alterna cada N segundos el pixel shader con y sin las "
                     "escrituras de color en las pasadas sin color");
REXCVAR_DEFINE_BOOL(nfsmw_sombras_sin_vegetacion, true, "NFSMW",
                    "No dibujar en el mapa de sombras lo que lleva prueba de alfa: arboles, arbustos y vallas de "
                    "alambre. Los arboles dejan de proyectar sombra");
// The same as the Vulkan build's (nfsmw_nativo_destinos.cpp), read once.
REXCVAR_DEFINE_BOOL(nfsmw_nativo_rampa_gamma, true, "NFSMW",
                    "Renderizador nativo: aplica en la salida la rampa de gamma que carga el juego, como la pantalla "
                    "de la Xbox 360 (sin ella, los medios tonos y las sombras salen mas oscuros). false: la imagen tal "
                    "cual, como antes de la build 137")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// The same as the Vulkan build's (nfsmw_nativo_destinos.cpp).
REXCVAR_DEFINE_INT32(nfsmw_nativo_leer_resueltas_texels, 4096, "NFSMW",
                     "Renderizador nativo: las texturas resueltas de hasta estos texels se copian "
                     "tambien a la memoria del invitado, que el juego lee para su exposicion (0 = "
                     "ninguna; 4096 = 64x64, las que usa la exposicion; 57600 = 320x180)");
REXCVAR_DEFINE_BOOL(nfsmw_nativo_saltar_borrados_repetidos, true, "NFSMW",
                    "Renderizador nativo (20/09 noche): saltarse un borrado cuando el destino ya esta borrado "
                    "con ese mismo valor y no se ha dibujado nada desde entonces. No cambia ni un pixel; "
                    "'borrados saltados' en el informe C2 dice cuantos se ahorran");
REXCVAR_DEFINE_BOOL(nfsmw_nativo_resolver_sin_copia, true, "NFSMW",
                    "Renderizador nativo (17/09, build 154; por defecto desde la 161, medido en consola: -2,36 ms "
                    "de los 7,41 de copias): al resolver un destino entero a una textura del mismo "
                    "tamano y formato, intercambia las imagenes en vez de copiar los pixeles");
REXCVAR_DEFINE_BOOL(nfsmw_nativo_intercambiar_sin_borrado, true, "NFSMW",
                    "Renderizador nativo (20/09): intercambiar la imagen tambien cuando la orden de resolve no "
                    "borra el destino. Se lleva por delante la copia de 1600x1600 del segundo mapa de sombras "
                    "(2,4 ms reales). Si el juego dibuja encima sin borrar, se restaura");
REXCVAR_DEFINE_BOOL(nfsmw_nativo_sombra_minimo, true, "NFSMW",
                    "Renderizador nativo (25/09, build 184): el mapa de sombras del mundo ya no se restaura copiando "
                    "1600x1600; los coches se dibujan sobre el destino borrado y el mundo muestrea el minimo de las dos "
                    "texturas. Misma imagen. Necesita la biblioteca con tfetch2DSombraMin. Se comprueba sola. false = "
                    "copiar como antes");
REXCVAR_DECLARE(bool, nfsmw_nativo_pcf_barato);  // nfsmw_dk_dibujos.cpp
REXCVAR_DEFINE_BOOL(nfsmw_nativo_frontal_perezoso, true, "NFSMW",
                    "Renderizador nativo (25/09, build 184): el Swap pinta el frontal desde su destino de render en vez "
                    "de copiarlo antes a la textura. Misma imagen; con FXAA se copia como siempre. false = copiar "
                    "siempre");
// deko3d only.
REXCVAR_DEFINE_BOOL(nfsmw_dk_borrar_area_util, true, "NFSMW",
                    "deko3d: los borrados solo cubren las filas que el juego usa del destino (la escena de 1280x720 "
                    "vive en un destino de 1280x1280); si algo llega mas abajo, esa banda se borra antes. Misma imagen. "
                    "false = borrar el destino entero");
REXCVAR_DEFINE_BOOL(nfsmw_dk_borrado_color_aplazado, true, "NFSMW",
                    "deko3d: el borrado de un destino de color se hace al volver a usarlo, como el de profundidad (y "
                    "deja pintar el frontal desde el destino). false = se borra en el acto");
REXCVAR_DEFINE_BOOL(nfsmw_dk_borrado_z_aplazado, true, "NFSMW",
                    "deko3d: el borrado de una profundidad se hace al volver a usarla para dibujar, justo despues de "
                    "enlazarla, para que el ZCULL (que deko3d tira al cambiar de profundidad) empiece el pase valido. "
                    "false = se borra en el acto");
REXCVAR_DEFINE_BOOL(nfsmw_dk_compresion_profundidad, true, "NFSMW",
                    "deko3d: los destinos de profundidad (y sus texturas resueltas) con compresion por hardware: menos "
                    "ancho de banda en la escena y borrados casi gratis. Sus copias van por el motor 3D. false = sin "
                    "comprimir, como antes")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_dk_compresion_color, true, "NFSMW",
                    "deko3d: los destinos de color con compresion por hardware (DkImageFlags_HwCompression), como "
                    "SwitchWakerHD. false = sin comprimir")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(nfsmw_dk_subida_mb, 8, "NFSMW",
                     "deko3d: MB del anillo de subida por ranura de trabajo (vertices, indices, constantes y "
                     "texturas). Si un fotograma no cabe se envia y sigue en la siguiente ranura")
    .range(8, 128)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(nfsmw_dk_perfil_gpu_s, 0, "NFSMW",
                     "deko3d: cada cuantos segundos se mide un fotograma dibujo a dibujo en la GPU (una marca de tiempo "
                     "antes y despues de cada dibujo; ese fotograma va algo mas lento) para el informe de pases y "
                     "shaders mas caros. 0 = nunca");
REXCVAR_DEFINE_BOOL(nfsmw_dk_perfil_barrera, true, "NFSMW",
                    "deko3d: en el fotograma medido, el primer dibujo de cada pase se mide despues de que la GPU acabe "
                    "todo lo anterior (una barrera completa), para no contarle trabajo ajeno (copias, borrados, esperas)");
REXCVAR_DEFINE_BOOL(nfsmw_dk_perfil_variantes, true, "NFSMW",
                    "deko3d: en el fotograma medido, los dibujos a pantalla completa con texturas que se pueden repetir "
                    "se dibujan ademas con el sampler 0, con texturas vacias de 1x1 y escribiendo solo el destino 0, "
                    "antes de su copia real: que parte de su coste es el muestreo, la lectura o la salida");
REXCVAR_DEFINE_INT32(nfsmw_dk_geometria_mb, 16, "NFSMW",
                     "deko3d: MB para los vertices e indices que se repiten entre fotogramas (nfsmw_dk_geometria.h): "
                     "un rango visto dos veces con el mismo contenido (XXH3) se queda y los dibujos siguientes lo usan "
                     "sin copiarlo ni convertirlo. 0 = apagado, todo al anillo como antes")
    .range(0, 256)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(nfsmw_dk_geometria_muestreo, true, "NFSMW",
                    "deko3d: los rangos guardados se recomprueban leyendo 1 de cada 8 lineas de 64 bytes (rotando, "
                    "asi cada linea se lee al menos cada 8 fotogramas) mas la primera y la ultima, en vez de todo. Las "
                    "20000 primeras comprobaciones hacen tambien la huella completa: con un solo desacuerdo se apaga "
                    "solo. false = huella completa cada fotograma")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DECLARE(bool, nfsmw_dk_diag_skip_prepass);
REXCVAR_DEFINE_BOOL(t3dotm_debug_probes, false, "NFSMW",
                    "deko3d: enable every-120-frame GPU readback/PPM capture probes and verbose pass diagnostics");
REXCVAR_DEFINE_BOOL(t3dotm_hardware_occlusion, true, "NFSMW",
                    "deko3d: asynchronous zero-stall hardware DkCounter_SamplesPassed occlusion culling for UE3");

extern "C" void RexSwitchPerfCount(unsigned id);

// The 30 FPS guard (nfsmw_guardia_30) lives in nfsmw_recorte_sombras.cpp.
namespace rex::x360 {

// Guest waits handled by the ring thread (nfsmw_nativo_peticion.h). The Vulkan build defines it in
// nfsmw_nativo_dibujos.cpp; this build has no upload deduplication yet.
std::atomic<uint32_t> g_sincronizaciones_anillo{0};

namespace {

namespace gr = rex::graphics;
namespace xenos = rex::graphics::xenos;
using deko::ContextoSalidaDeko3d;

constexpr uint32_t kAltoMaximoDestino = 2048;
constexpr uint32_t kRanuras = 3;
// Read-backs per work slot: a frame has two of 64x64 (32 KB); room for 16 of them.
constexpr uint32_t kBytesLecturaRanura = 256u << 10;
// The shadow map (nfsmw_nativo_sombra_minimo): its side, and the clean cycles watched before applying (~10 s of race).
constexpr uint32_t kLadoSombras = 1600;
constexpr uint64_t kSombraMinimoCiclos = 300;
// GPU timestamps per work slot (16 bytes each in the core's report block) and the end-of-work category.
constexpr uint32_t kMarcasPorRanura = 128;
constexpr uint8_t kGpuFin = 0xFF;

// With 4-byte texels, DesplazamientoMosaico2D(x, y, pitch, 2) is
// (((x >> 5) + (y >> 5) * (pitch aligned to 32 >> 5)) << 12) + table[(y & 31) * 32 + (x & 31)]:
// the part inside the 32x32 tile does not depend on the pitch (the Vulkan path's TablaMosaico2DTexel4).
const std::array<uint16_t, 1024>& TablaMosaico2DTexel4() {
  static const std::array<uint16_t, 1024> tabla = [] {
    std::array<uint16_t, 1024> t{};
    for (int32_t y = 0; y < 32; ++y) {
      for (int32_t x = 0; x < 32; ++x) {
        t[size_t(y) * 32 + size_t(x)] = uint16_t(DesplazamientoMosaico2D(x, y, 32, 2));
      }
    }
    return t;
  }();
  return tabla;
}

// Direct3D 11 16.8 fixed point with rounding, like ui::FloatToD3D11Fixed16p8.
int32_t Fijo16p8(float valor) {
  if (!(std::abs(valor) >= 1.0f / 512.0f)) {
    return 0;
  }
  const double escalado = std::clamp(double(valor) * 256.0, -2147483392.0, 2147483392.0);
  return int32_t(std::lround(escalado));
}

int32_t ExtenderSigno15(uint32_t valor) { return int32_t(valor << 17) >> 17; }

DkImageView VistaCompleta(const DkImage& imagen) {
  DkImageView v;
  dkImageViewDefaults(&v, &imagen);
  return v;
}

std::filesystem::path RutaCache() { return rex::filesystem::GetExecutableFolder() / "cache" / "nfsmw_dksh.bin"; }

// ---- The output pass's shaders (GLSL for uam). The same work as the Vulkan path's nfsmw_salida_rampa_gamma.frag
// (see it for the reasons): a full-screen triangle, the source's texel, and the game's ramp.
constexpr const char* kVsSalida = R"(#version 460
void main() {
  vec2 p = vec2(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0);
  gl_Position = vec4(p, 0.0, 1.0);
}
)";

// The ramp is a 256x1 texture, not a uniform array: each pixel indexes it with its own color, and a uniform array
// indexed by a different value in every lane of a warp is read one lane at a time (the constant cache serializes
// divergent addresses). It cost 2.3-2.5 ms per frame at 307.2 MHz.
constexpr const char* kFsRampa = R"(
layout(binding = 0) uniform sampler2D origen;
layout(binding = 1) uniform sampler2D tabla;
layout(std140, binding = 0) uniform Rampa {
  vec4 mezcla;   // saturacion, vibracion, 1 / gamma (GRADUACION)
  vec4 efectos;  // vineta, lineas (GRADUACION)
  ivec4 desplazamiento;
  vec4 inverso;
} rampa;
layout(location = 0) out vec4 color;

const vec3 kPesosLuma = vec3(0.299, 0.587, 0.114);

float Luma(vec2 uv) { return dot(textureLod(origen, uv, 0.0).rgb, kPesosLuma); }

vec3 Fxaa(vec2 uv) {
  vec2 paso = rampa.inverso.xy;
  vec3 rgb_centro = textureLod(origen, uv, 0.0).rgb;
  float luma_centro = dot(rgb_centro, kPesosLuma);
  float luma_no = Luma(uv + vec2(-paso.x, -paso.y));
  float luma_ne = Luma(uv + vec2(paso.x, -paso.y));
  float luma_so = Luma(uv + vec2(-paso.x, paso.y));
  float luma_se = Luma(uv + vec2(paso.x, paso.y));
  float luma_min = min(luma_centro, min(min(luma_no, luma_ne), min(luma_so, luma_se)));
  float luma_max = max(luma_centro, max(max(luma_no, luma_ne), max(luma_so, luma_se)));
  if (luma_max - luma_min < max(0.0833, luma_max * 0.166)) {
    return rgb_centro;
  }
  vec2 direccion = vec2(-((luma_no + luma_ne) - (luma_so + luma_se)), (luma_no + luma_so) - (luma_ne + luma_se));
  float reduccion = max((luma_no + luma_ne + luma_so + luma_se) * (0.25 * 0.125), 1.0 / 128.0);
  float inversa_min = 1.0 / (min(abs(direccion.x), abs(direccion.y)) + reduccion);
  direccion = clamp(direccion * inversa_min, vec2(-8.0), vec2(8.0)) * paso;
  vec3 rgb_a = 0.5 * (textureLod(origen, uv + direccion * (1.0 / 3.0 - 0.5), 0.0).rgb +
                      textureLod(origen, uv + direccion * (2.0 / 3.0 - 0.5), 0.0).rgb);
  vec3 rgb_b = rgb_a * 0.5 + 0.25 * (textureLod(origen, uv + direccion * -0.5, 0.0).rgb +
                                     textureLod(origen, uv + direccion * 0.5, 0.0).rgb);
  float luma_b = dot(rgb_b, kPesosLuma);
  return (luma_b < luma_min || luma_b > luma_max) ? rgb_a : rgb_b;
}

void main() {
  ivec2 pixel = ivec2(gl_FragCoord.xy) - rampa.desplazamiento.xy;
  vec3 texel;
#if FXAA
  texel = Fxaa((vec2(uvec2(pixel)) + 0.5) * rampa.inverso.xy);
#elif EXACTA
  texel = texelFetch(origen, pixel, 0).rgb;
#else
  texel = textureLod(origen, (vec2(uvec2(pixel)) + 0.5) * rampa.inverso.xy, 0.0).rgb;
#endif
#if RAMPA
  ivec3 i = ivec3(texel * 255.0 + 0.5);
  vec3 c = vec3(texelFetch(tabla, ivec2(i.r, 0), 0).r, texelFetch(tabla, ivec2(i.g, 0), 0).g,
                texelFetch(tabla, ivec2(i.b, 0), 0).b);
#else
  vec3 c = texel;
#endif
#if GRADUACION
  float luma = dot(max(c, 0.0), vec3(0.2126, 0.7152, 0.0722));
  c = mix(vec3(luma), c, rampa.mezcla.x);
  float saturado = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
  c = mix(vec3(luma), c, 1.0 + rampa.mezcla.y * (1.0 - clamp(saturado, 0.0, 1.0)));
  c = pow(max(c, vec3(0.0001)), vec3(rampa.mezcla.z));
  vec2 uv = (vec2(uvec2(pixel)) + 0.5) * rampa.inverso.xy;
  float v = rampa.efectos.x;
  c *= (1.0 - v * max(0.0, 1.0 - uv.y / 0.42)) * (1.0 - v * max(0.0, 1.0 - (1.0 - uv.y) / 0.42)) *
       (1.0 - v * max(0.0, 1.0 - uv.x / 0.42)) * (1.0 - v * max(0.0, 1.0 - (1.0 - uv.x) / 0.42));
  if ((uint(pixel.y) % 3u) == 0u) {
    c *= 1.0 - rampa.efectos.y * 0.7;
  }
  c = clamp(c, 0.0, 1.0);
#endif
  color = vec4(c, 1.0);
}
)";

// The 3D engine's copies (Copiar3D): the source's texel at this pixel plus the offset, as color or as depth.
constexpr const char* kFsCopiaColor = R"(#version 460
layout(binding = 0) uniform sampler2D origen;
layout(std140, binding = 0) uniform Copia {
  ivec4 desplazamiento;
  vec4 escala;
} copia;
layout(location = 0) out vec4 color;
void main() {
  color = texelFetch(origen, ivec2(gl_FragCoord.xy) + copia.desplazamiento.xy, 0) * copia.escala.x;
}
)";
constexpr const char* kFsCopiaProfundidad = R"(#version 460
layout(binding = 0) uniform sampler2D origen;
layout(std140, binding = 0) uniform Copia {
  ivec4 desplazamiento;
} copia;
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy) * max(copia.desplazamiento.z, 1) + copia.desplazamiento.xy;
  gl_FragDepth = texelFetch(origen, p, 0).r;
}
)";

constexpr uint32_t kRampaExacta = 1, kRampaGraduacion = 2, kRampaFxaa = 4;
constexpr uint32_t kBytesUboRampa = 4 * 16;  // mezcla, efectos, desplazamiento, inverso (the ramp is a texture)

// RB_COLOR_CLEAR (low 32 bits) + RB_COLOR_CLEAR_LO (high) as a float clear value for the host format that
// FormatoHostDestinoColor gives for that guest format (the Vulkan path's clear decode, render_target_cache.cpp).
void DecodificarColorBorrado(uint32_t formato, uint64_t valor, float salida[4]) {
  DecodificarColorBorradoDestino(formato, valor, salida);
}

}  // namespace

// ---- Construction

RenderDk::RenderDk(deko::ProveedorDeko3d& proveedor, rex::memory::Memory* memoria, rex::x360::RenderHooks& hooks)
    : proveedor_(proveedor), compilador_(proveedor.compilador()), memoria_(memoria), hooks_(hooks) {
  deko::ConfigNucleo config;
  config.ranuras = kRanuras;
  config.mb_subida = uint32_t(REXCVAR_GET(nfsmw_dk_subida_mb));
  config.kb_comandos = 2048;
  config.kb_previos = 512;
  config.mb_codigo = 8;
  config.mb_trozo_imagenes = 8;
  config.descriptores_imagen = 8192;
  config.descriptores_sampler = 1024;
  nucleo_.Crear(proveedor_.dispositivo(), config);
  geometria_.Crear(nucleo_, uint32_t(REXCVAR_GET(nfsmw_dk_geometria_mb)), REXCVAR_GET(nfsmw_dk_geometria_muestreo));
  // T3DOTM's main 3D scene pass is 1040x592 (not 1280x720): classify >=1040 passes as kGpuEscena.
  g_ancho_escena.store(1040, std::memory_order_relaxed);
  descriptores_por_liberar_.resize(kRanuras);
  lecturas_.resize(kRanuras);
  oclusion_ranuras_.resize(kRanuras);
  marcas_.resize(kRanuras);
  lectura_bloque_ = nucleo_.CrearBloqueLectura(kRanuras * kBytesLecturaRanura, "lecturas de vuelta (por ranura)");
  lectura_cpu_ = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(lectura_bloque_));
  lectura_gpu_ = dkMemBlockGetGpuAddr(lectura_bloque_);
  if (REXCVAR_GET(t3dotm_hardware_occlusion)) {
    oclusion_bloque_ =
        nucleo_.CrearBloqueLectura(kRanuras * kBytesOclusionRanura, "consultas de oclusion (por ranura)");
    if (oclusion_bloque_) {
      oclusion_cpu_ = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(oclusion_bloque_));
      oclusion_gpu_ = dkMemBlockGetGpuAddr(oclusion_bloque_);
    }
  }
  if (REXCVAR_GET(nfsmw_dk_perfil_gpu_s) > 0) {
    perfil_bloque_ = nucleo_.CrearBloqueLectura(kMarcasPerfil * 32, "perfil de la GPU por dibujo");
    perfil_cpu_ = static_cast<uint8_t*>(dkMemBlockGetCpuAddr(perfil_bloque_));
    perfil_gpu_ = dkMemBlockGetGpuAddr(perfil_bloque_);
    perfil_marcas_.reserve(kMarcasPerfil);
    perfil_ns_ = deko::AhoraNs();
  }
  rampa_gamma_ = REXCVAR_GET(nfsmw_nativo_rampa_gamma);
  for (uint32_t i = 0; i < 256; ++i) {
    const uint16_t v = uint16_t((i * 1023 + 127) / 255);
    rampa_juego_[i] = {v, v, v};
  }
  RecalcularRampa();

  // The DKSH cache: the console's own, or the one the PC tool made (shaders/dksh) next to the NRO.
  std::string motivo;
  const std::filesystem::path ruta_precomp = rex::filesystem::GetExecutableFolder() / "shadercache_dksh.bin";
  if (std::filesystem::is_regular_file(ruta_precomp)) {
    if (cache_.VincularArchivo(ruta_precomp, motivo)) {
      REXLOG_INFO("[deko3d] cache de DKSH precompilada vinculada en disco: {} entradas de {}",
                  cache_.total_size(), ruta_precomp.string());
    } else {
      REXLOG_WARN("[deko3d] cache de DKSH precompilada {} no se usa: {}", ruta_precomp.string(), motivo);
    }
  }
  const std::filesystem::path ruta_consola = RutaCache();
  if (std::ifstream f(ruta_consola, std::ios::binary); f) {
    std::vector<uint8_t> datos((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (cache_.Cargar(datos, motivo)) {
      REXLOG_INFO("[deko3d] cache de DKSH de consola: {} entradas (+{} en disco) de {}",
                  cache_.size(), cache_.total_size() - cache_.size(), ruta_consola.string());
    } else {
      REXLOG_WARN("[deko3d] cache de DKSH {} no se usa: {}", ruta_consola.string(), motivo);
    }
  }
  if (!cache_.total_size()) {
    REXLOG_WARN("[deko3d] sin cache de DKSH: cada shader se compila en la consola la primera vez que se usa");
  }
  cache_guardada_ns_ = deko::AhoraNs();

  const deko::Compilador::Resultado vacio = compilador_.Compilar(false, "#version 460\nvoid main() {}\n");
  if (vacio.ok) {
    fs_vacio_valido_ = nucleo_.CargarShader(fs_vacio_, vacio.dksh, "fragmentos vacio");
  }
  if (!fs_vacio_valido_) {
    REXLOG_ERROR("[deko3d] no se pudo compilar el pixel shader vacio: {}", vacio.log);
  }
  CrearShadersSalida();
  AsegurarTrabajo();
  CrearVacias();
  REXLOG_INFO("[deko3d] destinos: etapa P2 (videos, menus y titulo): {} MB de subida por ranura, compresion de color "
              "{}, rampa de gamma {}",
              config.mb_subida, REXCVAR_GET(nfsmw_dk_compresion_color) ? "SI" : "no", rampa_gamma_ ? "SI" : "no");
}

RenderDk::~RenderDk() {
  if (nucleo_.TrabajoAbierto()) {
    CerrarTrabajo();
  }
  nucleo_.EsperarGpu();
  GuardarCacheSiHaceFalta(true);
  if (guardando_.joinable()) {
    guardando_.join();
  }
  geometria_.Destruir();
  nucleo_.Destruir();
}

// ---- Frames and work slots

void RenderDk::AsegurarTrabajo() {
  if (nucleo_.TrabajoAbierto()) {
    return;
  }
  nucleo_.EmpezarTrabajo(++trabajo_);
  if (REXCVAR_GET(t3dotm_debug_probes) && trabajo_ >= 400 && trabajo_ <= 520) {
    REXLOG_INFO("[dk] trabajo {} abierto (ranura {})", trabajo_, trabajo_ % kRanuras);
  }
  // The descriptors freed the last time this slot was recorded: its fence has just been waited for. The same for
  // the read-backs recorded then, if Presentar has not written them yet.
  auto& libres = descriptores_por_liberar_[trabajo_ % kRanuras];
  descriptores_libres_.insert(descriptores_libres_.end(), libres.begin(), libres.end());
  libres.clear();
  EscribirLecturas(uint32_t(trabajo_ % kRanuras));
  lecturas_[trabajo_ % kRanuras].trabajo = trabajo_;
  EscribirOclusion(uint32_t(trabajo_ % kRanuras));
  oclusion_ranuras_[trabajo_ % kRanuras].trabajo = trabajo_;
  LeerMarcasGpu(uint32_t(trabajo_ % kRanuras));
  dedupe_.NuevoFotograma(trabajo_);  // a new upload ring: the copies of the previous works are not here
  geometria_.NuevoTrabajo(trabajo_);
  InicioDeTrabajo();
}

void RenderDk::InicioDeTrabajo() {
  DkCmdBuf cmd = nucleo_.comandos();
  marcas_[trabajo_ % kRanuras].clear();
  MarcarGpu(kGpuOtros);  // the work's start
  // Another command list: what the previous one drew may still be in flight when a transfer of this one starts.
  trabajo_3d_sin_barrera_ = true;
  transferencia_sin_barrera_ = false;
  rop_sin_barrera_ = false;  // the Fragments barrier above made it visible
  copia3d_pendiente_ = false;
  // What an earlier submission sampled or wrote (the previous output pass, the presenter's paint of the same image)
  // is done before this one's draws; the caches forget what the CPU rewrote in this slot's memory.
  dkCmdBufBarrier(cmd, DkBarrier_Fragments,
                  DkInvalidateFlags_Image | DkInvalidateFlags_Shader | DkInvalidateFlags_Descriptors);
  dkCmdBufTiledCacheOp(cmd, DkTiledCacheOp_Disable);
  nucleo_.BindDescriptores();
  OlvidarEstado();
}

void RenderDk::CerrarTrabajo() {
  if (!nucleo_.TrabajoAbierto()) {
    return;
  }
  EmitirCieloPendiente();  // the deferred sky belongs to this work's pass
  // The fence is released by the 3D engine: a transfer still running on the copy engine is waited for first (the
  // read-backs are read when the fence has passed).
  if (transferencia_sin_barrera_) {
    BarreraTransferencia();
    transferencia_sin_barrera_ = false;
  }
  MarcarGpu(kGpuFin);
  nucleo_.TerminarTrabajo();
  if (trabajo_ >= 400 && trabajo_ <= 520) {
    REXLOG_INFO("[dk] trabajo {} cerrado y enviado (ranura {})", trabajo_, trabajo_ % kRanuras);
  }
}

void RenderDk::MarcarGpu(uint32_t categoria) {
  if (!nucleo_.TrabajoAbierto()) {
    return;
  }
  std::vector<uint8_t>& m = marcas_[trabajo_ % kRanuras];
  // The same category goes on; past the limit the last segment absorbs the rest (the end always fits).
  if (categoria != kGpuFin && ((!m.empty() && m.back() == categoria) || m.size() + 2 > kMarcasPorRanura)) {
    return;
  }
  dkCmdBufReportCounter(nucleo_.comandos(), DkCounter_Timestamp,
                        nucleo_.ConsultasGpu() + ((trabajo_ % kRanuras) * kMarcasPorRanura + m.size()) * 16);
  m.push_back(uint8_t(categoria));
}

void RenderDk::LeerMarcasGpu(uint32_t ranura) {
  std::vector<uint8_t>& m = marcas_[ranura];
  if (m.size() < 2 || m.back() != kGpuFin) {
    m.clear();
    return;
  }
  const uint8_t* const base = nucleo_.ConsultasCpu() + size_t(ranura) * kMarcasPorRanura * 16;
  auto marca = [&](size_t i) {
    uint64_t t = 0;
    std::memcpy(&t, base + i * 16 + 8, sizeof(t));
    return t;
  };
  uint64_t previa = marca(0);
  const uint64_t inicio = previa;
  for (size_t i = 1; i < m.size(); ++i) {
    const uint64_t t = marca(i);
    if (t >= previa && m[i - 1] < kGpuCategorias) {
      gpu_categorias_ns_[m[i - 1]] += uint64_t(double(t - previa) * deko::kNsPorUnidadGpu);
    }
    previa = t;
  }
  if (previa > inicio) {
    gpu_ns_ += uint64_t(double(previa - inicio) * deko::kNsPorUnidadGpu);
    ++gpu_trabajos_;
  }
  // The GPU idle between the previous work's end and this one's start; longer than 100 ms is a pause, not a gap.
  if (marca_fin_previa_ && inicio > marca_fin_previa_) {
    const double hueco = double(inicio - marca_fin_previa_) * deko::kNsPorUnidadGpu;
    if (hueco < 100e6) {
      gpu_categorias_ns_[kGpuHuecoEntreTrabajos] += uint64_t(hueco);
    }
  }
  marca_fin_previa_ = previa;
  m.clear();
}

bool RenderDk::CambiarDeRanura() {
  ++cambios_ranura_;
  CerrarTrabajo();
  AsegurarTrabajo();
  return true;
}

void RenderDk::OlvidarEstado() {
  g_ = Grabado{};
  constantes_trabajo_ = UINT64_MAX;
  compartidas_trabajo_ = UINT64_MAX;
}

void RenderDk::BarreraTransferencia() {
  dkCmdBufBarrier(nucleo_.comandos(), DkBarrier_Full, DkInvalidateFlags_Image);
  ++barreras_;
}

void RenderDk::AntesDeTransferir() {
  if (trabajo_3d_sin_barrera_) {
    BarreraTransferencia();  // the draws that wrote the source, and the ones that sampled the destination
    trabajo_3d_sin_barrera_ = false;
  }
  transferencia_sin_barrera_ = true;
}

void RenderDk::AntesDe3D() {
  if (transferencia_sin_barrera_) {
    // The transfer is done and the texture caches forget the old texels (and ZCULL, if a depth changed).
    dkCmdBufBarrier(nucleo_.comandos(), DkBarrier_Full,
                    DkInvalidateFlags_Image | (invalidar_zcull_ ? DkInvalidateFlags_Zcull : 0u));
    ++barreras_;
    transferencia_sin_barrera_ = false;
    invalidar_zcull_ = false;
    copia3d_pendiente_ = false;
  } else if (copia3d_pendiente_) {
    // A 3D copy: what it wrote is sampled from now on, and its source may be written (cleared, drawn on) next.
    dkCmdBufBarrier(nucleo_.comandos(), DkBarrier_Fragments,
                    DkInvalidateFlags_Image | (invalidar_zcull_ ? DkInvalidateFlags_Zcull : 0u));
    ++barreras_fragmentos_;
    copia3d_pendiente_ = false;
    invalidar_zcull_ = false;
  } else if (invalidar_zcull_) {
    dkCmdBufBarrier(nucleo_.comandos(), DkBarrier_None, DkInvalidateFlags_Zcull);
    invalidar_zcull_ = false;
  }
  trabajo_3d_sin_barrera_ = true;
  rop_sin_barrera_ = true;
}

bool RenderDk::Copiar3D(const ImagenDk& origen, uint32_t x0, uint32_t y0, uint32_t ancho, uint32_t alto,
                        ImagenDk& destino, uint32_t dx, uint32_t dy, float escala, int32_t paso_origen) {
  const bool z = destino.profundidad;
  if (!vs_salida_valido_ || !(z ? fs_copia_profundidad_valido_ : fs_copia_color_valido_)) {
    return false;
  }
  AsegurarTrabajo();
  EmitirCieloPendiente();  // the copy binds other targets
  const deko::Subida ubo = Reservar(256, DK_UNIFORM_BUF_ALIGNMENT);
  if (!ubo) {
    return false;
  }
  const int32_t paso = std::max<int32_t>(paso_origen, 1);
  const int32_t desplazamiento[4] = {int32_t(x0) - int32_t(dx) * paso, int32_t(y0) - int32_t(dy) * paso, paso, 0};
  std::memcpy(ubo.cpu, desplazamiento, sizeof(desplazamiento));
  const float escalas[4] = {escala, escala, escala, escala};  // vec4 escala at offset 16 (std140)
  std::memcpy(ubo.cpu + 16, escalas, sizeof(escalas));
  const uint32_t ranura = VistaDe(origen, 0x688, z ? 0 /* RRRR */ : 0x688);
  DkCmdBuf cmd = nucleo_.comandos();
  MarcarGpu(kGpuCopias);
  if (transferencia_sin_barrera_) {
    BarreraTransferencia();  // a copy engine transfer wrote what this reads (or reads what this writes)
    transferencia_sin_barrera_ = false;
    copia3d_pendiente_ = false;
    rop_sin_barrera_ = false;
  }
  if (rop_sin_barrera_ || copia3d_pendiente_) {
    // The source was drawn (or copied into) since the last barrier: its writes must reach the texture units.
    dkCmdBufBarrier(cmd, DkBarrier_Fragments,
                    DkInvalidateFlags_Image | (invalidar_zcull_ ? DkInvalidateFlags_Zcull : 0u));
    ++barreras_fragmentos_;
    rop_sin_barrera_ = false;
    copia3d_pendiente_ = false;
    invalidar_zcull_ = false;
  }
  DkImageView vista;
  dkImageViewDefaults(&vista, &destino.imagen);
  if (z) {
    dkCmdBufBindRenderTargets(cmd, nullptr, 0, &vista);
  } else {
    dkCmdBufBindRenderTarget(cmd, &vista, nullptr);
  }
  const DkViewport vp = {float(dx), float(dy), float(ancho), float(alto), 0.0f, 1.0f};
  const DkScissor tijera = {dx, dy, ancho, alto};
  dkCmdBufSetViewports(cmd, 0, &vp, 1);
  static const DkViewportSwizzle kIdentidad = {DkSwizzle_PositiveX, DkSwizzle_PositiveY, DkSwizzle_PositiveZ,
                                                DkSwizzle_PositiveW};
  dkCmdBufSetViewportSwizzles(cmd, 0, &kIdentidad, 1);
  dkCmdBufSetScissors(cmd, 0, &tijera, 1);
  DkRasterizerState rs;
  dkRasterizerStateDefaults(&rs);
  rs.cullMode = DkFace_None;
  DkColorState cs;
  dkColorStateDefaults(&cs);
  DkColorWriteState cws;
  dkColorWriteStateDefaults(&cws);
  if (z) {
    cws.masks = 0;
  }
  DkDepthStencilState ds;
  dkDepthStencilStateDefaults(&ds);
  ds.depthTestEnable = z;
  ds.depthWriteEnable = z;
  ds.depthCompareOp = DkCompareOp_Always;
  ds.stencilTestEnable = false;
  dkCmdBufBindRasterizerState(cmd, &rs);
  dkCmdBufBindColorState(cmd, &cs);
  dkCmdBufBindColorWriteState(cmd, &cws);
  dkCmdBufBindDepthStencilState(cmd, &ds);
  dkCmdBufBindVtxAttribState(cmd, nullptr, 0);
  dkCmdBufBindVtxBufferState(cmd, nullptr, 0);
  const DkShader* shaders[2] = {&vs_salida_, z ? &fs_copia_profundidad_ : &fs_copia_color_};
  dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, shaders, 2);
  dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 0, ubo.gpu, 256);
  dkCmdBufBindTexture(cmd, DkStage_Fragment, 0, dkMakeTextureHandle(ranura, 0));
  dkCmdBufDraw(cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
  ++copias_3d_;
  copia3d_pendiente_ = true;
  trabajo_3d_sin_barrera_ = true;  // for a copy engine transfer that comes next
  OlvidarEstado();
  return true;
}

deko::Subida RenderDk::Reservar(uint32_t bytes, uint32_t alineacion) {
  AsegurarTrabajo();
  deko::Subida s = nucleo_.Reservar(bytes, alineacion);
  if (!s && bytes + alineacion <= (nucleo_.config().mb_subida << 20)) {
    CambiarDeRanura();
    s = nucleo_.Reservar(bytes, alineacion);
  }
  return s;
}

// ---- Images

bool RenderDk::CrearImagen(ImagenDk& imagen, DkImageType tipo, DkImageFormat formato, uint32_t ancho, uint32_t alto,
                           uint32_t capas, uint32_t niveles, uint32_t flags, const char* que) {
  if (!ancho || !alto || ancho > 16384 || alto > 16384) {
    REXLOG_WARN("[deko3d] {} de {}x{}: tamano imposible", que, ancho, alto);
    return false;
  }
  DkImageLayoutMaker m;
  dkImageLayoutMakerDefaults(&m, nucleo_.dispositivo());
  m.type = tipo;
  m.flags = flags;
  m.format = formato;
  m.dimensions[0] = ancho;
  m.dimensions[1] = alto;
  m.dimensions[2] = tipo == DkImageType_Cubemap ? 6 : (tipo == DkImageType_3D ? capas : 1);
  m.mipLevels = std::max(niveles, 1u);
  const bool comprimido = formato >= DkImageFormat_RGB_BC1 && formato <= DkImageFormat_RG_BC5_Snorm;
  deko::ArreglarTamanoDeTesela(m, comprimido ? (alto + 3) / 4 : alto);
  DkImageLayout disposicion;
  dkImageLayoutInitialize(&disposicion, &m);
  const uint64_t bytes = dkImageLayoutGetSize(&disposicion);
  if (bytes >= (1ull << 31)) {
    return false;
  }
  imagen.memoria = nucleo_.ReservarImagen(uint32_t(bytes), dkImageLayoutGetAlignment(&disposicion));
  dkImageInitialize(&imagen.imagen, &disposicion, imagen.memoria.bloque, imagen.memoria.offset);
  imagen.tipo = tipo;
  imagen.formato = formato;
  imagen.ancho = ancho;
  imagen.alto = alto;
  imagen.capas = tipo == DkImageType_Cubemap ? 6 : capas;
  imagen.niveles = m.mipLevels;
  imagen.profundidad = formato == DkImageFormat_Z24S8 || formato == DkImageFormat_ZF32_X24S8;
  imagen.viva = true;
  imagen.serie = ++serie_imagenes_;
  return true;
}

void RenderDk::DestruirImagen(ImagenDk& imagen) {
  if (!imagen.viva) {
    return;
  }
  LiberarDescriptoresDe(imagen.serie);
  nucleo_.LiberarImagenLuego(imagen.memoria);
  imagen = ImagenDk{};
}

void RenderDk::PrepararDestino(ImagenDk& imagen) {
  AsegurarTrabajo();
  MarcarGpu(kGpuBorrados);
  // v70: this game never issues a depth clear through RB_COPY_CONTROL (v68/v69: no depth-clear request at all) and
  // its depth test is GreaterEqual (v66) with a reversed viewport depth range 1..0 (v67). A new depth target cleared
  // to 1.0 therefore rejects every fragment; clear new depth targets to 0.0 (far plane in reversed Z) instead.
  borrado_previo_[imagen.serie] = {0, dibujados_};
  EmitirCieloPendiente();
  AntesDe3D();
  DkCmdBuf cmd = nucleo_.comandos();
  const DkImageView vista = VistaCompleta(imagen.imagen);
  const DkScissor tijera = {0, 0, imagen.ancho, imagen.alto};
  imagen.alto_borrado = imagen.alto;
  imagen.banda_sucia = false;
  imagen.borrado_z = 0.0f;
  imagen.borrado_estencil = 0;
  std::fill(std::begin(imagen.borrado_color), std::end(imagen.borrado_color), 0.0f);
  if (imagen.profundidad) {
    dkCmdBufBindRenderTargets(cmd, nullptr, 0, &vista);
    dkCmdBufSetScissors(cmd, 0, &tijera, 1);
    dkCmdBufClearDepthStencil(cmd, true, 0.0f, 0xFF, 0);
  } else {
    dkCmdBufBindRenderTarget(cmd, &vista, nullptr);
    dkCmdBufSetScissors(cmd, 0, &tijera, 1);
    dkCmdBufClearColorFloat(cmd, 0, DkColorMask_RGBA, 0.0f, 0.0f, 0.0f, 0.0f);
  }
  OlvidarEstado();
}

ImagenDk* RenderDk::DestinoColor(uint32_t base, uint32_t formato, uint32_t pitch) {
  if (!pitch) {
    Rechazar(7, "destino de render con pitch 0");
    return nullptr;
  }
  formato = CanonizarFormatoDestinoColor(formato);
  const uint64_t clave = (uint64_t(base) << 20) | (uint64_t(formato) << 16) | pitch;
  if (auto it = destinos_.find(clave); it != destinos_.end()) {
    return &it->second;
  }
  // The height from the pitch, as the Vulkan path (nfsmw_nativo_destinos.cpp, ObtenerDestino explains why).
  const uint32_t alto = std::min(kAltoMaximoDestino, std::max<uint32_t>(720, (pitch + 15) & ~15u));
  ImagenDk imagen;
  uint32_t flags = DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine;
  if (REXCVAR_GET(nfsmw_dk_compresion_color)) {
    flags |= DkImageFlags_HwCompression;
  }
  const DkImageFormat formato_host = FormatoHostDestinoColor(formato);
  if (formato_host == DkImageFormat_None) {
    Rechazar(200 + formato, "formato de destino de color todavia no soportado");
    return nullptr;
  }
  if (!CrearImagen(imagen, DkImageType_2D, formato_host, pitch, alto, 1, 1, flags, "destino de color")) {
    Rechazar(8, "no se pudo crear un destino de render");
    return nullptr;
  }
  REXLOG_INFO("[deko3d] destino de render base {:03X}, formato {}, {}x{}", base, formato, pitch, alto);
  ImagenDk& nueva = destinos_.emplace(clave, imagen).first->second;
  PrepararDestino(nueva);
  return &nueva;
}

ImagenDk* RenderDk::DestinoProfundidad(uint32_t base, uint32_t formato, uint32_t pitch) {
  if (!pitch) {
    Rechazar(11, "sin destino de profundidad (pitch 0)");
    return nullptr;
  }
  const uint64_t clave = (uint64_t(base) << 20) | (uint64_t(formato) << 16) | pitch;
  if (auto it = profundidades_.find(clave); it != profundidades_.end()) {
    return &it->second;
  }
  const uint32_t alto = std::min(kAltoMaximoDestino, std::max<uint32_t>(720, (pitch + 15) & ~15u));
  ImagenDk imagen;
  // Both guest depth formats (24-bit fixed and float) as D24S8, as the Vulkan path does on the console. No
  // compression: untested on deko3d, and copies broke it on nouveau (HowToDeko3d.md, section 5.10).
  static const uint32_t flags_z =
      DkImageFlags_UsageRender | (REXCVAR_GET(nfsmw_dk_compresion_profundidad) ? DkImageFlags_HwCompression : 0u);
  if (!CrearImagen(imagen, DkImageType_2D, DkImageFormat_Z24S8, pitch, alto, 1, 1, flags_z, "destino de profundidad")) {
    Rechazar(12, "no se pudo crear un destino de profundidad");
    return nullptr;
  }
  REXLOG_INFO("[deko3d] destino de profundidad base {:03X}, formato {}, {}x{}", base, formato, pitch, alto);
  ImagenDk& nueva = profundidades_.emplace(clave, imagen).first->second;
  PrepararDestino(nueva);
  return &nueva;
}

RenderDk::Resuelta* RenderDk::ObtenerResuelta(uint32_t base, uint32_t ancho, uint32_t alto, uint32_t formato,
                                              bool intercambio_rb, bool profundidad) {
  if (!ancho || !alto) {
    Rechazar(9, "copia a una textura de tamano 0");
    return nullptr;
  }
  const DkImageFormat formato_host = profundidad ? DkImageFormat_Z24S8 : FormatoHostResueltaColor(formato);
  if (formato_host == DkImageFormat_None) {
    Rechazar(500 + formato, "formato de textura resuelta todavia no soportado");
    return nullptr;
  }
  if (auto it = resueltas_.find(base); it != resueltas_.end()) {
    Resuelta& r = it->second;
    if (r.imagen.ancho == ancho && r.imagen.alto == alto && r.imagen.formato == formato_host) {
      if (r.formato_guest != formato || r.imagen.intercambio_rb != intercambio_rb) {
        ++generacion_resueltas_;  // changes the swizzle it is sampled with
      }
      r.formato_guest = formato;
      r.imagen.intercambio_rb = intercambio_rb;
      return &r;
    }
    if (frontal_.pendiente && frontal_.resuelta == &r) {
      frontal_.pendiente = false;
    }
    // Pool up to 4 size/format variants per guest base (e.g. 18F40000 alternates 520x296 RGBA8 shadow and 260x148
    // RGBA16F bloom every single frame). Swapping pooled images avoids 4 per-frame image allocations/destructions
    // and avoids bumping generacion_texturas_ (which invalidated the static world texture fetch cache every frame).
    auto& pool = resueltas_inactivas_[base];
    for (auto& cand : pool) {
      if (cand.imagen.ancho == ancho && cand.imagen.alto == alto && cand.imagen.formato == formato_host) {
        std::swap(r, cand);
        r.formato_guest = formato;
        r.imagen.intercambio_rb = intercambio_rb;
        ++generacion_resueltas_;
        SombraMinimoResueltaEscrita(base);
        return &r;
      }
    }
    const uint32_t flags_pool =
        profundidad ? DkImageFlags_UsageRender |
                          (REXCVAR_GET(nfsmw_dk_compresion_profundidad) ? DkImageFlags_HwCompression : 0u)
                    : DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine |
                          (REXCVAR_GET(nfsmw_dk_compresion_color) ? DkImageFlags_HwCompression : 0u);
    Resuelta nueva;
    if (!CrearImagen(nueva.imagen, DkImageType_2D, formato_host, ancho, alto, 1, 1, flags_pool, "textura resuelta")) {
      Rechazar(10, "no se pudo crear una textura resuelta");
      return nullptr;
    }
    nueva.formato_guest = formato;
    nueva.imagen.intercambio_rb = intercambio_rb;
    if (pool.size() >= 3) {
      DestruirImagen(pool.front().imagen);
      pool.erase(pool.begin());
    }
    pool.push_back(std::move(r));
    r = std::move(nueva);
    REXLOG_INFO("[deko3d] textura resuelta (pool) en {:08X}, {}x{}, formato {}{}", base, ancho, alto, formato,
                profundidad ? " (profundidad)" : "");
    ++generacion_resueltas_;
    SombraMinimoResueltaEscrita(base);
    return &r;
  }
  Resuelta r;
  // A depth texture has the depth targets' flags (resolves without copy swap their images).
  const uint32_t flags =
      profundidad ? DkImageFlags_UsageRender |
                        (REXCVAR_GET(nfsmw_dk_compresion_profundidad) ? DkImageFlags_HwCompression : 0u)
                  : DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine |
                        (REXCVAR_GET(nfsmw_dk_compresion_color) ? DkImageFlags_HwCompression : 0u);
  if (!CrearImagen(r.imagen, DkImageType_2D, formato_host, ancho, alto, 1, 1, flags, "textura resuelta")) {
    Rechazar(10, "no se pudo crear una textura resuelta");
    return nullptr;
  }
  r.formato_guest = formato;
  r.imagen.intercambio_rb = intercambio_rb;
  REXLOG_INFO("[deko3d] textura resuelta en {:08X}, {}x{}, formato {}{}", base, ancho, alto, formato,
              profundidad ? " (profundidad)" : "");
  ++generacion_texturas_;  // that address is now sampled from the resolved texture
  return &resueltas_.emplace(base, std::move(r)).first->second;
}

const ImagenDk* RenderDk::TexturaResuelta(uint32_t direccion) {
  if (frontal_.pendiente && direccion == frontal_.base) {
    MaterializarFrontal();  // a draw samples the front buffer: it gets the copy now
  } else if (frontal_obsoleta_ && direccion == frontal_obsoleta_) {
    // Painted from its target and sampled afterwards: the texture holds an older frame. Copies from now on.
    frontal_obsoleta_ = 0;
    if (!frontal_apagado_) {
      frontal_apagado_ = true;
      REXLOG_WARN("[deko3d] frontal perezoso: un dibujo muestrea el frontal {:08X} despues del Swap; se copia siempre "
                  "a partir de ahora",
                  direccion);
    }
  }
  const auto it = resueltas_.find(direccion);
  if (it == resueltas_.end() || !it->second.escrita) {
    return nullptr;
  }
  return &it->second.imagen;
}

// ---- Copies (resolve and clear)

bool RenderDk::Rechazar(uint32_t causa, const char* texto) {
  ++rechazados_;
  ++causas_[causa];
  Avisar(causa, texto);
  return false;
}

void RenderDk::Avisar(uint32_t causa, const char* texto) {
  if (avisados_.emplace(causa, true).second) {
    REXLOG_WARN("[deko3d] {} (causa {})", texto, causa);
  }
}

// The copy rectangle, as the Vulkan path computes it (nfsmw_nativo_destinos.cpp, Rectangulo).
bool RenderDk::Rectangulo(const RegistrosCopia& reg, uint32_t pitch, int32_t& x0, int32_t& y0, int32_t& x1,
                          int32_t& y1, int32_t* x1_exacto) {
  const uint32_t tipo = reg.fetch_vertices[0] & 0x3;
  const uint32_t direccion = reg.fetch_vertices[0] >> 2;
  const auto orden = static_cast<xenos::Endian>(reg.fetch_vertices[1] & 0x3);
  const uint32_t tamano = (reg.fetch_vertices[1] >> 2) & 0xFFFFFF;
  if (tipo != uint32_t(xenos::FetchConstantType::kVertex) || tamano != 3 * 2) {
    return Rechazar(5, "vertices de la copia en un formato no soportado");
  }
  const uint8_t* vertices = memoria_->TranslatePhysical(direccion * 4);
  const float medio_pixel = (reg.pa_su_vtx_cntl & 0x1) == uint32_t(xenos::PixelCenter::kD3DZero) ? 0.5f : 0.0f;
  int32_t fijo[6];
  for (int i = 0; i < 6; ++i) {
    float valor;
    std::memcpy(&valor, vertices + i * 4, sizeof(valor));
    fijo[i] = Fijo16p8(xenos::GpuSwap(valor, orden) + medio_pixel);
  }
  x0 = (std::min({fijo[0], fijo[2], fijo[4]}) + 127) >> 8;
  y0 = (std::min({fijo[1], fijo[3], fijo[5]}) + 127) >> 8;
  x1 = (std::max({fijo[0], fijo[2], fijo[4]}) + 127) >> 8;
  y1 = (std::max({fijo[1], fijo[3], fijo[5]}) + 127) >> 8;
  const int32_t desplazamiento_x = ExtenderSigno15(reg.pa_sc_window_offset & 0x7FFF);
  const int32_t desplazamiento_y = ExtenderSigno15((reg.pa_sc_window_offset >> 16) & 0x7FFF);
  if ((reg.pa_su_sc_mode_cntl >> 16) & 0x1) {  // vtx_window_offset_enable
    x0 += desplazamiento_x;
    y0 += desplazamiento_y;
    x1 += desplazamiento_x;
    y1 += desplazamiento_y;
  }
  int32_t izquierda = int32_t(reg.pa_sc_window_scissor_tl & 0x3FFF);
  int32_t arriba = int32_t((reg.pa_sc_window_scissor_tl >> 16) & 0x3FFF);
  int32_t derecha = int32_t(reg.pa_sc_window_scissor_br & 0x3FFF);
  int32_t abajo = int32_t((reg.pa_sc_window_scissor_br >> 16) & 0x3FFF);
  if (!((reg.pa_sc_window_scissor_tl >> 31) & 0x1)) {  // window_offset_disable
    izquierda += desplazamiento_x;
    arriba += desplazamiento_y;
    derecha += desplazamiento_x;
    abajo += desplazamiento_y;
  }
  izquierda = std::max(izquierda, 0);
  arriba = std::max(arriba, 0);
  derecha = std::max(derecha, izquierda);
  abajo = std::max(abajo, arriba);
  x0 = std::clamp(x0, izquierda, derecha);
  y0 = std::clamp(y0, arriba, abajo);
  x1 = std::clamp(x1, izquierda, derecha);
  y1 = std::clamp(y1, arriba, abajo);
  if (x1_exacto) {
    *x1_exacto = std::min(x1, int32_t(pitch));
  }
  x0 &= ~int32_t(7);  // D3D9 aligns to 8 (kResolveAlignmentPixels)
  y0 &= ~int32_t(7);
  x1 = (x1 + 7) & ~int32_t(7);
  y1 = (y1 + 7) & ~int32_t(7);
  const int32_t pitch_alineado = int32_t(pitch & ~uint32_t(7));
  x0 = std::min(x0, pitch_alineado);
  x1 = std::min(x1, pitch_alineado);
  if (x0 >= x1 || y0 >= y1) {
    return Rechazar(6, "rectangulo de copia vacio");
  }
  return true;
}

bool RenderDk::Copiar(const RegistrosCopia& reg) {
  AsegurarTrabajo();
  EmitirCieloPendiente();  // a resolve reads the pass's target: the deferred sky goes in first
  const uint32_t control = reg.rb_copy_control;
  const uint32_t origen = control & 0x7;
  bool borrar_color = (control >> 8) & 0x1;
  const uint32_t comando = (control >> 20) & 0x3;
  const bool copiar =
      comando == uint32_t(xenos::CopyCommand::kRaw) || comando == uint32_t(xenos::CopyCommand::kConvert);
  const uint32_t pitch = reg.rb_surface_info & 0x3FFF;
  const bool debug_probe_120 = REXCVAR_GET(t3dotm_debug_probes) && fotograma_ != 0 && (fotograma_ % 120) == 0;
  if (debug_probe_120) {
    const uint32_t info_fuente = origen < 4 ? reg.rb_color_info[origen] : reg.rb_depth_info;
    REXLOG_INFO("T3DOTM frame {} copy-call: control {:08X} origen {} pitch {} src_info {:08X} dest_base {:08X} "
                "dest_info {:08X} dest_pitch {:08X}",
                fotograma_, control, origen, pitch, info_fuente, reg.rb_copy_dest_base, reg.rb_copy_dest_info,
                reg.rb_copy_dest_pitch);
  }
  if (origen >= xenos::kMaxColorRenderTargets) {
    // From depth (IsClearingColor: a depth source clears no color).
    if (copiar) {
      CopiarProfundidad(reg, pitch, (control >> 9) & 0x1);
    }
    if ((control >> 9) & 0x1) {
      BorrarProfundidad(reg, pitch);
    }
    return true;
  }
  const uint32_t info_color = reg.rb_color_info[origen];
  const uint32_t formato_color = (info_color >> 16) & 0xF;
  if (FormatoHostDestinoColor(formato_color) == DkImageFormat_None) {
    return Rechazar(100 + formato_color, "formato de destino de render todavia no soportado");
  }
  int32_t x0, y0, x1, y1, x1_exacto = 0;
  if (!Rectangulo(reg, pitch, x0, y0, x1, y1, &x1_exacto)) {
    return false;
  }
  const uint32_t base_edram = info_color & 0xFFF;
  const uint32_t fmt_canon = CanonizarFormatoDestinoColor(formato_color);
  ImagenDk* destino_render = DestinoColor(base_edram, fmt_canon, pitch);
  if (!destino_render) {
    return false;
  }
  ImagenDk* fuente_copia = destino_render;
  DkCmdBuf cmd = nucleo_.comandos();
  if (copiar) {
    if (debug_probe_120 && (info_color & 0xFFF) == 0x3C2) {
      REXLOG_INFO("T3DOTM frame {} copy3C2: control {:08X} borrar_color {} destino_base {:08X}", fotograma_, control,
                  borrar_color, reg.rb_copy_dest_base);
    }
    const uint32_t info_destino = reg.rb_copy_dest_info;
    const uint32_t formato_destino = (info_destino >> 7) & 0x3F;
    // RB_COPY_DEST_INFO.copy_dest_exp_bias (6-bit signed at bit 16): the resolve scales the color by 2^bias.
    const int32_t exp_bias = int32_t(info_destino << 10) >> 26;
    // v97: v96 set this to 1.0 on the theory that the texture-fetch exp_adjust was missing. The v96 log shows every
    // post-process sampler's fetch exp_adjust is 0 (S0=...e0, S1...e0, ...), so that theory was wrong: the -3 is
    // really part of the hardware pipeline. Restore the 2^exp_bias scale exactly as v95.
    const float escala = std::exp2(float(exp_bias));
    const bool sesgado = exp_bias != 0;
    Resuelta* resuelta = nullptr;
    uint32_t dx = 0, dy = 0;
    uint32_t base_resuelta = 0;
    if ((info_destino >> 3) & 0x1) {
      Rechazar(3, "copia a textura 3D o array: todavia no");
    } else if (FormatoHostResueltaColor(formato_destino) == DkImageFormat_None) {
      Rechazar(200 + formato_destino, "formato de copia todavia no soportado");
    } else {
      const uint32_t pitch_destino = reg.rb_copy_dest_pitch & 0x3FFF;
      const uint32_t alto_destino = (reg.rb_copy_dest_pitch >> 16) & 0x3FFF;
      // 4 bytes per texel: the base in multiples of 32 texels (GetResolveInfo).
      const uint32_t base_x = uint32_t(x0) & ~uint32_t(31);
      const uint32_t base_y = uint32_t(y0) & ~uint32_t(31);
      const uint32_t base = reg.rb_copy_dest_base + uint32_t(DesplazamientoMosaico2D(int32_t(base_x), int32_t(base_y),
                                                                                     pitch_destino, 2));
      dx = uint32_t(x0) - base_x;
      dy = uint32_t(y0) - base_y;
      base_resuelta = base & 0x1FFFFFFF;
      // The copy destination gives the texture's pitch (a multiple of 32 texels) and its real height, not its width.
      // A resolve from the left edge that is narrower than the pitch by less than 32 texels is the whole texture and
      // the rest is padding: the texture is created at that width, or it is sampled across the padding too (with
      // nfsmw_resolucion_interna = escena_960x540 the 240-wide bloom lived in a 256-wide texture and the bloom,
      // shadows and reflections came out shifted to the left). At 1280x720 every resolved width is a multiple of 32.
      const uint32_t ancho_resolve = uint32_t(x1 - x0);
      const uint32_t ancho_real =
          (x0 == 0 && x1_exacto > 0 && uint32_t(x1_exacto) <= ancho_resolve) ? uint32_t(x1_exacto) : ancho_resolve;
      const uint32_t ancho_textura =
          x0 == 0 && ancho_real < pitch_destino && ancho_real + 32 > pitch_destino ? ancho_real : pitch_destino;
      resuelta = ObtenerResuelta(base & 0x1FFFFFFF, ancho_textura, alto_destino, formato_destino,
                                 (info_destino >> 24) & 0x1, false);
    }
    if (resuelta) {
      const uint32_t pedido_ancho = std::min(uint32_t(x1 - x0), fuente_copia->ancho - uint32_t(x0));
      const uint32_t pedido_alto = std::min(uint32_t(y1 - y0), fuente_copia->alto - uint32_t(y0));
      const uint32_t cabe_ancho = resuelta->imagen.ancho > dx ? resuelta->imagen.ancho - dx : 0;
      const uint32_t cabe_alto = resuelta->imagen.alto > dy ? resuelta->imagen.alto - dy : 0;
      const uint32_t ancho = std::min(pedido_ancho, cabe_ancho);
      const uint32_t alto = std::min(pedido_alto, cabe_alto);
      // A scene larger than its resolved texture (an internal resolution above the front buffer's) is shrunk with
      // a linear blit, as the Vulkan path does; otherwise it is copied texel for texel.
      const bool encoger = cabe_ancho && cabe_alto &&
                           (pedido_ancho * 4 >= cabe_ancho * 5 || pedido_alto * 4 >= cabe_alto * 5);
      // nfsmw_nativo_frontal_perezoso: the whole scene to the front buffer of the last Swap, not read back.
      const int32_t maximo_lectura = REXCVAR_GET(nfsmw_nativo_leer_resueltas_texels);
      const bool se_lee = maximo_lectura > 0 && uint64_t(ancho) * alto <= uint64_t(maximo_lectura);
      static const bool frontal_perezoso = REXCVAR_GET(nfsmw_nativo_frontal_perezoso);
      // The lazy front buffer paints from the target without a copy (escala 1): not when this resolve is biased.
      const bool frontal = frontal_perezoso && !frontal_apagado_ && !sesgado && base_resuelta == ultimo_frontal_ &&
                           !encoger && !se_lee && x0 == 0 && y0 == 0 && dx == 0 && dy == 0 &&
                           ancho == resuelta->imagen.ancho && alto == resuelta->imagen.alto;
      // What the resolve reads must be there: the useful area grows to it, a pending clear is done, the band too.
      if (y1 > 0) {
        fuente_copia->alto_usado =
            std::max(fuente_copia->alto_usado, std::min(uint32_t(y1), fuente_copia->alto));
      }
      if (debug_probe_120 && (info_color & 0xFFF) == 0x3C2) {
        REXLOG_INFO("T3DOTM frame {} resolve-3C2: dest {:08X} x {} y {} w {} h {} borrado_pendiente {}", fotograma_,
                    base_resuelta, x0, y0, ancho, alto, fuente_copia->borrado_pendiente);
      }
      HacerBorradoPendiente(*fuente_copia);
      CompletarBanda(*fuente_copia, uint32_t(std::max(y1, 0)), false, 0);
      if (frontal && uint32_t(x0) < fuente_copia->ancho && ancho && alto) {
        if (frontal_.pendiente && frontal_.base != base_resuelta) {
          MaterializarFrontal();
        }
        frontal_ = {true, base_resuelta, fuente_copia, resuelta, ancho, alto};
        frontal_obsoleta_ = 0;
        resuelta->escrita = true;
        ++resuelta->imagen.version;
        SombraMinimoResueltaEscrita(base_resuelta);
        ++frontales_ahorrados_;
      } else if (uint32_t(x0) < fuente_copia->ancho && uint32_t(y0) < fuente_copia->alto && ancho && alto) {
        const DkImageView origen_vista = VistaCompleta(fuente_copia->imagen);
        const DkImageView destino_vista = VistaCompleta(resuelta->imagen.imagen);
        // On the 3D engine, except the shrink (a linear blit) and the small resolves the game reads back (their
        // read-back is a copy engine transfer: both go there, one after the other, with no barrier between).
        // A biased resolve needs the 3D-engine shader (the copy engine and the linear blit cannot scale); the small
        // resolves the game reads back otherwise go straight to the copy engine (their read-back follows it).
        const bool copia3d =
            !encoger && !(se_lee && !sesgado) &&
            Copiar3D(*fuente_copia, uint32_t(x0), uint32_t(y0), ancho, alto, resuelta->imagen, dx, dy, escala);
        if (!copia3d) {
          MarcarGpu(kGpuCopias);
          AntesDeTransferir();
          if (encoger) {
            if (sesgado) {
              Avisar(600, "resolve con exp_bias durante el encogido lineal: no se aplica el sesgo");
            }
            const DkImageRect a = {uint32_t(x0), uint32_t(y0), 0, pedido_ancho, pedido_alto, 1};
            const DkImageRect b = {dx, dy, 0, cabe_ancho, cabe_alto, 1};
            dkCmdBufBlitImage(cmd, &origen_vista, &a, &destino_vista, &b, DkBlitFlag_FilterLinear, 0);
          } else {
            if (sesgado) {
              Avisar(601, "resolve con exp_bias por el motor de copias: no se aplica el sesgo");
            }
            const DkImageRect a = {uint32_t(x0), uint32_t(y0), 0, ancho, alto, 1};
            const DkImageRect b = {dx, dy, 0, ancho, alto, 1};
            dkCmdBufCopyImage(cmd, &origen_vista, &a, &destino_vista, &b, 0);
          }
        }
        resuelta->escrita = true;
        ++resuelta->imagen.version;
        SombraMinimoResueltaEscrita(base_resuelta);
        ++copias_;
        if (encoger) {
          LeerResuelta(reg, resuelta->imagen, x0, y0, dx, dy, cabe_ancho, cabe_alto);
        } else {
          LeerResuelta(reg, resuelta->imagen, x0, y0, dx, dy, ancho, alto);
        }
        OlvidarEstado();
      }
      // v259: when nfsmw_dk_diag_skip_prepass skips the start-of-frame pitch-1040 depth prepass, the early resolve of
      // D=000f1@1040 into 1959D000 captures an empty Z=0 (far-plane) buffer. Post-3C2 passes (atmospheric fog PS D58B,
      // sun light-shaft occlusion PS F23A -> PS AE5C, soft particles, and DOF PS 5187) sample 1959D000 and treat all
      // foreground geometry/characters as infinitely far unoccluded pixels, darkening them with a black fog/sun-mask
      // layer. Now that 3C2f3 has written the exact scene depth into D=000f1@1040, refresh 1959D000 immediately.
      if (REXCVAR_GET(nfsmw_dk_diag_skip_prepass) && (info_color & 0xFFF) == 0x3C2 && pitch == 1040 &&
          ultima_resuelta_z1040_fotograma_ == fotograma_) {
        ImagenDk* z1040 = DestinoProfundidad(0x000, 1, 1040);
        auto it_z = resueltas_.find(ultima_resuelta_z1040_);
        if (z1040 && it_z != resueltas_.end() && it_z->second.imagen.profundidad) {
          RestaurarContenido(*z1040, true);
          HacerBorradoPendiente(*z1040);
          const uint32_t wz = std::min({ancho, z1040->ancho, it_z->second.imagen.ancho});
          const uint32_t hz = std::min({alto, z1040->alto, it_z->second.imagen.alto});
          if (wz && hz) {
            if (!Copiar3D(*z1040, 0, 0, wz, hz, it_z->second.imagen, 0, 0)) {
              MarcarGpu(kGpuCopias);
              AntesDeTransferir();
              const DkImageView oz = VistaCompleta(z1040->imagen);
              const DkImageView dz = VistaCompleta(it_z->second.imagen.imagen);
              const DkImageRect rz = {0, 0, 0, wz, hz, 1};
              dkCmdBufCopyImage(nucleo_.comandos(), &oz, &rz, &dz, &rz, 0);
            }
            it_z->second.escrita = true;
            ++it_z->second.imagen.version;
            OlvidarEstado();
            static uint32_t v259_zsync_logs = 0;
            if (v259_zsync_logs < 8) {
              ++v259_zsync_logs;
              REXLOG_INFO("[v259] synced post-3C2 scene depth D=000f1@1040 -> {:08X} ({}x{})",
                          ultima_resuelta_z1040_, wz, hz);
            }
          }
        }
        if (z1040 && ultima_resuelta_z560_fotograma_ == fotograma_) {
          auto it_z2 = resueltas_.find(ultima_resuelta_z560_);
          if (it_z2 != resueltas_.end() && it_z2->second.imagen.profundidad) {
            const uint32_t wz2 = std::min(z1040->ancho / 2, it_z2->second.imagen.ancho);
            const uint32_t hz2 = std::min(alto / 2, it_z2->second.imagen.alto);
            if (wz2 && hz2 && Copiar3D(*z1040, 0, 0, wz2, hz2, it_z2->second.imagen, 0, 0, 1.0f, 2)) {
              it_z2->second.escrita = true;
              ++it_z2->second.imagen.version;
              OlvidarEstado();
              static uint32_t v260_zhalf_logs = 0;
              if (v260_zhalf_logs < 8) {
                ++v260_zhalf_logs;
                REXLOG_INFO("[v260] synced post-3C2 half-res depth D=000f1@1040 -> {:08X} ({}x{})",
                            ultima_resuelta_z560_, wz2, hz2);
              }
            }
          }
        }
      }
      // v95: record the 1E1g12 resolve destination and whether the normal next step (resolving 1E1g3, the scene copy,
      // into the same temp) happened before 3D5f2.
      // v258: now that 1E1f3 and 1E1f12 share the canonicalized EDRAM 1E1 surface, resolving 1E1f12 already resolves
      // the combined scene + fog + translucent VFX image directly; no synthetic overwrite is needed.
      if ((info_color & 0xFFF) == 0x1E1 && formato_color == 12) {
        ultima_resuelta_1e1g12_ = base_resuelta;
        ultima_resuelta_1e1g12_fotograma_ = fotograma_;
        escala_ultima_resuelta_1e1g12_ = escala;
        falta_resuelta_escena_ = false;
      } else if ((info_color & 0xFFF) == 0x1E1 && formato_color == 3 && base_resuelta == ultima_resuelta_1e1g12_) {
        falta_resuelta_escena_ = false;
      }
      // v61 bring-up: sample the 1040-wide source right after its resolve and the just-resolved texture before
      // the next resolve recreates it with another format. This is the point where 190A0000 still holds the
      // format-7 (RGB10A2) content; at Presentar it has already been recreated as format 32 (RGBA16F).
      if (debug_probe_120) {
        auto muestra_resolve = [&](const char* prefijo, const DkImage& image, DkImageFormat formato, uint32_t ancho,
                                   uint32_t alto, uint32_t base, uint32_t fmt_guest) {
          if (!probe_.WantsSample(fotograma_, formato, ancho, alto)) {
            return;
          }
          char nombre[48];
          std::snprintf(nombre, sizeof(nombre), "%s%08Xg%u", prefijo, base, fmt_guest);
          auto cmd = nucleo_.comandos();
          dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
          probe_.Record(nucleo_, nombre, image, formato, 0, 0, ancho, alto);
          dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
        };
        if (destino_render->ancho == 1040 && destino_render->alto == 1040) {
          muestra_resolve("S", destino_render->imagen, destino_render->formato, destino_render->ancho,
                          destino_render->alto, info_color & 0xFFF, formato_color);
        }
        if (resuelta->imagen.ancho == 1040 && resuelta->imagen.alto == 592) {
          muestra_resolve("T", resuelta->imagen.imagen, resuelta->imagen.formato, resuelta->imagen.ancho,
                          resuelta->imagen.alto, base_resuelta, formato_destino);
        }
      }
    }
  }
  // nfsmw_nativo_saltar_borrados_repetidos: the target already holds that value and nothing has been drawn since.
  static const bool saltar_repetidos = REXCVAR_GET(nfsmw_nativo_saltar_borrados_repetidos);
  if (borrar_color && saltar_repetidos) {
    const uint64_t valor = uint64_t(reg.rb_color_clear) | (uint64_t(reg.rb_color_clear_lo) << 32);
    const auto it = borrado_previo_.find(destino_render->serie);
    if (it != borrado_previo_.end() && it->second.dibujos == dibujados_ && it->second.valor == valor) {
      ++borrados_saltados_;
      borrar_color = false;
    }
  }
  if (borrar_color) {
    const uint64_t valor = uint64_t(reg.rb_color_clear) | (uint64_t(reg.rb_color_clear_lo) << 32);
    if (fotograma_ != 0 && (fotograma_ % 120) == 0) {
      static uint32_t n = 0;
      if (n < 200) {
        ++n;
        REXLOG_INFO("T3DOTM frame {} color-clear: base {:03X} fmt {} pitch {} value {:08X}{:08X}", fotograma_,
                    info_color & 0xFFF, formato_color, pitch, reg.rb_color_clear, reg.rb_color_clear_lo);
      }
    }
    borrado_previo_[destino_render->serie] = {valor, dibujados_};
    DecodificarColorBorrado(formato_color, valor, destino_render->borrado_color);
    // Done when the target is next bound (EmpezarPase), resolved or painted, not now: the front buffer may still be
    // painted from it, and a later clear makes this one unnecessary.
    destino_render->borrado_pendiente = true;
    ++borrados_;
    static const bool aplazar = REXCVAR_GET(nfsmw_dk_borrado_color_aplazado);
    if (aplazar) {
      ++borrados_aplazados_;
    } else {
      HacerBorradoPendiente(*destino_render);
    }
  }
  if ((control >> 9) & 0x1) {
    BorrarProfundidad(reg, pitch);
  }
  return true;
}

void RenderDk::BorrarProfundidad(const RegistrosCopia& reg, uint32_t pitch) {
  const uint32_t info = reg.rb_depth_info;
  {
    static uint32_t n = 0;
    if (n < 40) {
      ++n;
      REXLOG_INFO("T3DOTM frame {} depth-clear call: depth_info {:08X} pitch {} clear {:08X}", fotograma_, info,
                  pitch, reg.rb_depth_clear);
    }
  }
  ImagenDk* profundidad = DestinoProfundidad(info & 0xFFF, (info >> 16) & 0x1, pitch);
  if (!profundidad) {
    return;
  }
  SombraMinimoAntesDeBorrar(*profundidad);
  profundidad->contenido_invalido = false;  // cleared: what a swap took away is no longer needed
  static const bool saltar_repetidos = REXCVAR_GET(nfsmw_nativo_saltar_borrados_repetidos);
  EstadoBorrado& previo = borrado_previo_[profundidad->serie];
  if (saltar_repetidos && previo.dibujos == dibujados_ && previo.valor == reg.rb_depth_clear) {
    ++borrados_saltados_;
    return;
  }
  previo = {reg.rb_depth_clear, dibujados_};
  ++borrados_profundidad_;
  profundidad->borrado_z = float(reg.rb_depth_clear >> 8) / 16777215.0f;
  profundidad->borrado_estencil = uint8_t(reg.rb_depth_clear & 0xFF);
  profundidad->borrado_pendiente = true;
  {
    static uint32_t n = 0;
    if (n < 40) {
      ++n;
      REXLOG_INFO("T3DOTM frame {} depth-clear request: base {:03X} fmt {} pitch {} raw {:08X} z {:.6f} stencil {:02X}",
                  fotograma_, info & 0xFFF, (info >> 16) & 0x1, pitch, reg.rb_depth_clear,
                  profundidad->borrado_z, profundidad->borrado_estencil);
    }
  }
  static const bool aplazar = REXCVAR_GET(nfsmw_dk_borrado_z_aplazado);
  if (aplazar) {
    ++borrados_aplazados_;  // done when the target is next bound (EmpezarPase), copied or swapped
    return;
  }
  HacerBorradoPendiente(*profundidad);
}

void RenderDk::HacerBorradoPendiente(ImagenDk& destino) {
  if (!destino.borrado_pendiente) {
    return;
  }
  if (fotograma_ != 0 && (fotograma_ % 120) == 0 && !destino.profundidad) {
    static uint32_t n = 0;
    if (n < 100) {
      ++n;
      REXLOG_INFO("T3DOTM frame {} apply-pending-color: serie {} {}x{}", fotograma_, destino.serie, destino.ancho,
                  destino.alto);
    }
  }
  AntesDeCambiarDestino(&destino);
  destino.borrado_pendiente = false;
  AsegurarTrabajo();
  EmitirCieloPendiente();
  AntesDe3D();
  MarcarGpu(kGpuBorrados);
  const DkImageView vista = VistaCompleta(destino.imagen);
  if (destino.profundidad) {
    dkCmdBufBindRenderTargets(nucleo_.comandos(), nullptr, 0, &vista);
  } else {
    dkCmdBufBindRenderTarget(nucleo_.comandos(), &vista, nullptr);
  }
  BorrarFilas(destino, 0, 0, AltoDeBorrado(destino));
  OlvidarEstado();
}

uint32_t RenderDk::AltoDeBorrado(const ImagenDk& destino) const {
  static const bool area_util = REXCVAR_GET(nfsmw_dk_borrar_area_util);
  if (!area_util || !destino.alto_usado) {
    return destino.alto;
  }
  return std::min(destino.alto, (destino.alto_usado + 7) & ~7u);
}

void RenderDk::BorrarFilas(ImagenDk& destino, uint32_t i, uint32_t desde, uint32_t hasta) {
  if (hasta <= desde) {
    return;
  }
  DkCmdBuf cmd = nucleo_.comandos();
  const DkScissor tijera = {0, desde, destino.ancho, hasta - desde};
  dkCmdBufSetScissors(cmd, 0, &tijera, 1);  // clears respect the scissor (HowToDeko3d.md, section 6, item 9)
  if (destino.profundidad) {
    // The clear also sets the ZCULL data of the bound depth (deko3d).
    dkCmdBufClearDepthStencil(cmd, true, destino.borrado_z, 0xFF, destino.borrado_estencil);
  } else {
    const float* c = destino.borrado_color;
    dkCmdBufClearColorFloat(cmd, i, DkColorMask_RGBA, c[0], c[1], c[2], c[3]);
  }
  destino.alto_borrado = desde == 0 ? hasta : std::max(destino.alto_borrado, hasta);
  destino.banda_sucia = destino.alto_borrado < destino.alto;
}

void RenderDk::CompletarBanda(ImagenDk& destino, uint32_t hasta, bool ligado, uint32_t i) {
  hasta = std::min(hasta, destino.alto);
  if (hasta > destino.alto_usado) {
    destino.alto_usado = hasta;
  }
  // A pending clear will cover the useful area as it is when it is done.
  if (!destino.banda_sucia || hasta <= destino.alto_borrado || destino.borrado_pendiente) {
    return;
  }
  const uint32_t desde = destino.alto_borrado;
  const uint32_t hasta_banda = std::max(AltoDeBorrado(destino), std::min(destino.alto, (hasta + 7) & ~7u));
  ++bandas_completadas_;
  if (ligado) {
    BorrarFilas(destino, i, desde, hasta_banda);  // the target is bound in the current pass
    g_.valido = false;  // the scissor is the clear's
    return;
  }
  AntesDeCambiarDestino(&destino);
  AsegurarTrabajo();
  EmitirCieloPendiente();
  AntesDe3D();
  MarcarGpu(kGpuBorrados);
  const DkImageView vista = VistaCompleta(destino.imagen);
  if (destino.profundidad) {
    dkCmdBufBindRenderTargets(nucleo_.comandos(), nullptr, 0, &vista);
  } else {
    dkCmdBufBindRenderTarget(nucleo_.comandos(), &vista, nullptr);
  }
  BorrarFilas(destino, 0, desde, hasta_banda);
  OlvidarEstado();
}

void RenderDk::MaterializarFrontal() {
  if (!frontal_.pendiente) {
    return;
  }
  frontal_.pendiente = false;
  ++frontales_copiados_;
  ImagenDk& destino = frontal_.resuelta->imagen;
  if (!Copiar3D(*frontal_.destino, 0, 0, frontal_.ancho, frontal_.alto, destino, 0, 0)) {
    AsegurarTrabajo();
    MarcarGpu(kGpuCopias);
    AntesDeTransferir();
    const DkImageView origen_vista = VistaCompleta(frontal_.destino->imagen);
    const DkImageView destino_vista = VistaCompleta(destino.imagen);
    const DkImageRect rect = {0, 0, 0, frontal_.ancho, frontal_.alto, 1};
    dkCmdBufCopyImage(nucleo_.comandos(), &origen_vista, &rect, &destino_vista, &rect, 0);
  }
}

void RenderDk::IntercambiarImagenes(ImagenDk& destino, ImagenDk& resuelta) {
  std::swap(destino.imagen, resuelta.imagen);
  std::swap(destino.memoria, resuelta.memoria);
  std::swap(destino.serie, resuelta.serie);  // the descriptors go with their image
  ++generacion_texturas_;  // the address now samples another image: the per-fetch cache looks again
  borrado_previo_.erase(destino.serie);  // the target holds another image: its last clear no longer holds
  OlvidarEstado();  // the bound target, if it was this one, is another image now
  invalidar_zcull_ |= destino.profundidad;
  ++intercambios_;
}

void RenderDk::RestaurarContenido(ImagenDk& destino, bool para_resolver) {
  if (!destino.contenido_invalido) {
    return;
  }
  destino.contenido_invalido = false;
  const auto it = resueltas_.find(destino.resuelta_base);
  if (it == resueltas_.end() || it->second.imagen.ancho != destino.ancho || it->second.imagen.alto != destino.alto ||
      it->second.imagen.formato != destino.formato) {
    return;  // unknown where it went: the target keeps what it has, as the Vulkan path
  }
  // nfsmw_nativo_sombra_minimo: the car pass of the shadow map, drawn over a cleared target instead.
  if (!para_resolver && SombraMinimoEnVezDeRestaurar(destino)) {
    return;
  }
  AsegurarTrabajo();
  EmitirCieloPendiente();
  if (!Copiar3D(it->second.imagen, 0, 0, destino.ancho, destino.alto, destino, 0, 0)) {
    MarcarGpu(kGpuCopias);
    AntesDeTransferir();
    const DkImageView origen_vista = VistaCompleta(it->second.imagen.imagen);
    const DkImageView destino_vista = VistaCompleta(destino.imagen);
    const DkImageRect rect = {0, 0, 0, destino.ancho, destino.alto, 1};
    dkCmdBufCopyImage(nucleo_.comandos(), &origen_vista, &rect, &destino_vista, &rect, 0);
  }
  borrado_previo_.erase(destino.serie);
  invalidar_zcull_ |= destino.profundidad;
  destino.alto_borrado = destino.alto;  // all of it holds the texture's content now: no band left
  destino.banda_sucia = false;
  ++restauraciones_;
  OlvidarEstado();
}

// Depth to a resolved texture of the host depth format, which the draws sample as k_24_8: the Vulkan path's
// CopiarProfundidad without the scaled shadow map. A whole target resolved to a texture of its size and format (the
// 1600x1600 shadow maps) swaps images instead of copying (nfsmw_nativo_resolver_sin_copia), with or without the clear
// (nfsmw_nativo_intercambiar_sin_borrado); the target gets its content back if the game draws on it again first.
void RenderDk::CopiarProfundidad(const RegistrosCopia& reg, uint32_t pitch, bool borrara) {
  const uint32_t info_destino = reg.rb_copy_dest_info;
  if ((info_destino >> 3) & 0x1) {
    Rechazar(3, "copia a textura 3D o array: todavia no");
    return;
  }
  int32_t x0, y0, x1, y1, x1_exacto = 0;
  if (!Rectangulo(reg, pitch, x0, y0, x1, y1, &x1_exacto)) {
    return;
  }
  const uint32_t info = reg.rb_depth_info;
  ++copias_profundidad_;
  ImagenDk* profundidad = DestinoProfundidad(info & 0xFFF, (info >> 16) & 0x1, pitch);
  if (!profundidad) {
    return;
  }
  const uint32_t pitch_destino = reg.rb_copy_dest_pitch & 0x3FFF;
  const uint32_t alto_destino = (reg.rb_copy_dest_pitch >> 16) & 0x3FFF;
  const uint32_t base_x = uint32_t(x0) & ~uint32_t(31);
  const uint32_t base_y = uint32_t(y0) & ~uint32_t(31);
  const uint32_t base =
      (reg.rb_copy_dest_base + uint32_t(DesplazamientoMosaico2D(int32_t(base_x), int32_t(base_y), pitch_destino, 2))) &
      0x1FFFFFFF;
  const uint32_t dx = uint32_t(x0) - base_x;
  const uint32_t dy = uint32_t(y0) - base_y;
  const uint32_t formato_textura = ((info >> 16) & 0x1) ? 23 : 22;  // k_24_8_FLOAT : k_24_8
  // Its width as for color (the pitch is padded to 32 texels; see Copiar).
  const uint32_t ancho_resolve = uint32_t(x1 - x0);
  const uint32_t ancho_real =
      (x0 == 0 && x1_exacto > 0 && uint32_t(x1_exacto) <= ancho_resolve) ? uint32_t(x1_exacto) : ancho_resolve;
  const uint32_t ancho_textura =
      x0 == 0 && ancho_real < pitch_destino && ancho_real + 32 > pitch_destino ? ancho_real : pitch_destino;
  Resuelta* resuelta = ObtenerResuelta(base, ancho_textura, alto_destino, formato_textura, false, true);
  if (!resuelta) {
    return;
  }
  const uint32_t ancho = std::min({uint32_t(x1 - x0), profundidad->ancho - uint32_t(x0), resuelta->imagen.ancho - dx});
  const uint32_t alto = std::min({uint32_t(y1 - y0), profundidad->alto - uint32_t(y0), resuelta->imagen.alto - dy});
  if (!ancho || !alto || uint32_t(x0) >= profundidad->ancho || uint32_t(y0) >= profundidad->alto ||
      dx >= resuelta->imagen.ancho || dy >= resuelta->imagen.alto) {
    return;
  }
  if ((info & 0xFFF) == 0 && ((info >> 16) & 0x1) == 1 && pitch == 1040 && dx == 0 && dy == 0) {
    ultima_resuelta_z1040_ = base;
    ultima_resuelta_z1040_fotograma_ = fotograma_;
  } else if ((info & 0xFFF) == 0x3D5 && ((info >> 16) & 0x1) == 1 && pitch == 560 && dx == 0 && dy == 0) {
    ultima_resuelta_z560_ = base;
    ultima_resuelta_z560_fotograma_ = fotograma_;
  }
  AsegurarTrabajo();
  EmitirCieloPendiente();
  // What is resolved must be the target's real content: a swap may have taken it away, a clear may be pending, the
  // useful area grows to what is read.
  RestaurarContenido(*profundidad, true);
  if (y1 > 0) {
    profundidad->alto_usado = std::max(profundidad->alto_usado, std::min(uint32_t(y1), profundidad->alto));
  }
  HacerBorradoPendiente(*profundidad);
  CompletarBanda(*profundidad, uint32_t(std::max(y1, 0)), false, 0);
  static const bool sin_copia = REXCVAR_GET(nfsmw_nativo_resolver_sin_copia);
  const bool entero = x0 == 0 && y0 == 0 && dx == 0 && dy == 0 && ancho == profundidad->ancho &&
                      alto == profundidad->alto && resuelta->imagen.ancho == profundidad->ancho &&
                      resuelta->imagen.alto == profundidad->alto && resuelta->imagen.formato == profundidad->formato;
  if (sin_copia && entero && (borrara || REXCVAR_GET(nfsmw_nativo_intercambiar_sin_borrado))) {
    IntercambiarImagenes(*profundidad, resuelta->imagen);
    profundidad->contenido_invalido = true;  // its content is in the texture now
    profundidad->resuelta_base = base;
    resuelta->escrita = true;
    ++resuelta->imagen.version;
    SombraMinimoResueltaEscrita(base);
    SombraMinimoTrasIntercambio(*profundidad, base, borrara);
    return;
  }
  SombraMinimoCopiaDesde(*profundidad);
  // On the 3D engine (gl_FragDepth): compressed depth must not go through the copy engine.
  if (!Copiar3D(*profundidad, uint32_t(x0), uint32_t(y0), ancho, alto, resuelta->imagen, dx, dy)) {
    MarcarGpu(kGpuCopias);
    AntesDeTransferir();
    const DkImageView origen_vista = VistaCompleta(profundidad->imagen);
    const DkImageView destino_vista = VistaCompleta(resuelta->imagen.imagen);
    const DkImageRect a = {uint32_t(x0), uint32_t(y0), 0, ancho, alto, 1};
    const DkImageRect b = {dx, dy, 0, ancho, alto, 1};
    dkCmdBufCopyImage(nucleo_.comandos(), &origen_vista, &a, &destino_vista, &b, 0);
  }
  resuelta->escrita = true;
  ++resuelta->imagen.version;
  SombraMinimoResueltaEscrita(base);
  ++copias_;
  OlvidarEstado();
}

// ---- nfsmw_nativo_sombra_minimo (the Vulkan backend's, nfsmw_nativo_destinos.cpp, with the same guards)

void RenderDk::SombraMinimoDiferencia(const char* motivo, uint32_t dato) {
  ++sm_diferencias_;
  if (sm_fase_ != kSmApagada) {
    sm_fase_ = kSmApagada;
    REXLOG_ERROR("[deko3d] sombra por minimo: DIFERENCIA ({}; dato {:08X}). Se apaga para la sesion: el mapa de "
                 "sombras se vuelve a restaurar copiando",
                 motivo, dato);
  }
}

void RenderDk::SombraMinimoNoApto(const char* motivo, uint32_t dato) {
  if (sm_fase_ != kSmApagada) {
    sm_fase_ = kSmApagada;
    REXLOG_WARN("[deko3d] sombra por minimo: no se aplica en esta sesion ({}; dato {:08X})", motivo, dato);
  }
}

void RenderDk::SombraMinimoFalloCiclo(const char* motivo, uint32_t dato, bool permanente) {
  sm_ciclo_limpio_ = false;
  if (sm_ciclo_borrado_) {
    SombraMinimoDiferencia(motivo, dato);
  } else if (permanente) {
    SombraMinimoNoApto(motivo, dato);
  }
}

bool RenderDk::SombraMinimoEncendido() const {
  return REXCVAR_GET(nfsmw_nativo_sombra_minimo) && REXCVAR_GET(nfsmw_nativo_pcf_barato);
}

// After a whole depth target was resolved by swapping: without a clear it starts a cycle (the texture got the world),
// with a clear after the car pass it ends it (the texture got the cars).
void RenderDk::SombraMinimoTrasIntercambio(const ImagenDk& destino, uint32_t base, bool borrara) {
  if (destino.ancho != kLadoSombras || destino.alto != kLadoSombras) {
    return;
  }
  if (!borrara) {
    if (sm_estado_ == kSmCoches && sm_ciclo_borrado_) {
      SombraMinimoDiferencia("el destino con los coches solos se resuelve sin borrar", base);
    }
    if (sm_estado_ != kSmLibre) {
      sm_limpios_seguidos_ = 0;
    }
    sm_estado_ = kSmTrasMundo;
    sm_destino_ciclo_ = &destino;
    sm_mundo_ciclo_ = base;
    sm_ciclo_limpio_ = true;
    sm_ciclo_borrado_ = false;
    sm_mundo_reescrito_ = false;
    sm_encendido_ = SombraMinimoEncendido();
    return;
  }
  if (sm_estado_ != kSmCoches || &destino != sm_destino_ciclo_) {
    if (sm_estado_ != kSmLibre) {
      sm_limpios_seguidos_ = 0;
    }
    sm_estado_ = kSmLibre;
    return;
  }
  sm_estado_ = kSmLibre;
  ++sm_ciclos_;
  if (sm_ciclo_borrado_) {
    if (base != sm_coches_) {
      SombraMinimoDiferencia("la resolucion de los coches va a otra textura", base);
      sm_coches_ = base;
    }
    sm_virtual_ = true;
    sm_virtual_valida_ = !sm_mundo_reescrito_;
    if (sm_mundo_reescrito_) {
      SombraMinimoDiferencia("la textura del mundo se volvio a escribir dentro del ciclo", sm_mundo_);
    }
    ++sm_ciclos_aplicados_;
    return;
  }
  if (base != sm_coches_ || sm_mundo_ciclo_ != sm_mundo_ || sm_destino_ciclo_ != sm_destino_) {
    if (sm_fase_ == kSmAplicando) {
      SombraMinimoNoApto("aparece un ciclo de mapa de sombras distinto del aprendido (el dato es su textura)", base);
      return;
    }
    sm_coches_ = base;
    sm_mundo_ = sm_mundo_ciclo_;
    sm_destino_ = sm_destino_ciclo_;
    sm_limpios_seguidos_ = 0;
  }
  sm_limpios_seguidos_ = (sm_ciclo_limpio_ && !sm_mundo_reescrito_) ? sm_limpios_seguidos_ + 1 : 0;
  if (sm_fase_ == kSmMirando && sm_encendido_ && sm_limpios_seguidos_ >= kSombraMinimoCiclos) {
    sm_fase_ = kSmAplicando;
    REXLOG_INFO("[deko3d] sombra por minimo: APLICANDO tras {} ciclos limpios seguidos (mundo en {:08X}, coches en "
                "{:08X}): el pase de los coches se dibuja sobre el destino borrado y no se copia",
                sm_limpios_seguidos_, sm_mundo_, sm_coches_);
  }
}

// From RestaurarContenido: the target lost its content in a swap and is about to be drawn on. While applying, the car
// pass gets a clear to 1.0 (done when the pass binds it) instead of the world copied back.
bool RenderDk::SombraMinimoEnVezDeRestaurar(ImagenDk& destino) {
  if (&destino != sm_destino_ciclo_ || sm_estado_ != kSmTrasMundo) {
    if (&destino == sm_destino_ciclo_ && sm_estado_ == kSmCoches) {
      SombraMinimoFalloCiclo("el destino de los coches se restaura otra vez", destino.resuelta_base, false);
    }
    return false;
  }
  if (destino.resuelta_base != sm_mundo_ciclo_) {
    SombraMinimoFalloCiclo("el destino se restaura desde otra textura", destino.resuelta_base, false);
    return false;
  }
  sm_estado_ = kSmCoches;
  if (sm_fase_ != kSmAplicando || !sm_encendido_ || &destino != sm_destino_ || sm_mundo_ciclo_ != sm_mundo_ ||
      !sm_coches_) {
    return false;
  }
  destino.borrado_z = 1.0f;
  destino.borrado_estencil = 0;
  destino.borrado_pendiente = true;  // EmpezarPase clears it right after binding it
  borrado_previo_.erase(destino.serie);  // not the game's clear: its next one cannot be skipped
  sm_ciclo_borrado_ = true;
  return true;
}

void RenderDk::SombraMinimoCopiaDesde(const ImagenDk& origen) {
  if (&origen == sm_destino_ciclo_ && sm_estado_ != kSmLibre) {
    SombraMinimoFalloCiclo("se copia del destino del mapa de sombras a mitad del ciclo", 0, false);
  }
}

void RenderDk::SombraMinimoAntesDeBorrar(const ImagenDk& destino) {
  if (&destino == sm_destino_ciclo_ && sm_estado_ != kSmLibre) {
    sm_limpios_seguidos_ = 0;
    sm_estado_ = kSmLibre;
  }
}

void RenderDk::SombraMinimoResueltaEscrita(uint32_t base) {
  if (sm_virtual_) {
    if (base == sm_coches_) {
      sm_virtual_ = false;
    } else if (base == sm_mundo_) {
      sm_virtual_valida_ = false;
    }
  }
  if (sm_estado_ != kSmLibre && base == sm_mundo_ciclo_) {
    sm_mundo_reescrito_ = true;
  }
}

bool RenderDk::PaseDeCochesSombra(const ImagenDk* profundidad, bool solo_profundidad) {
  if (!profundidad || profundidad != sm_destino_ciclo_ || sm_estado_ != kSmCoches) {
    return false;
  }
  if (!solo_profundidad) {
    SombraMinimoFalloCiclo("el pase de los coches tiene destino de color", 0, true);
  }
  return true;
}

void RenderDk::DibujoDeCochesSombra(bool exacto, uint32_t control_z) {
  ++sm_dibujos_coches_;
  if (!exacto) {
    ++sm_dibujos_no_exactos_;
    SombraMinimoFalloCiclo("un dibujo de los coches no deja el minimo (el dato es su control de Z)", control_z, true);
  }
}

uint32_t RenderDk::DireccionSombraCoches() const {
  return (sm_virtual_ || (sm_encendido_ && sm_fase_ != kSmApagada)) ? sm_coches_ : 0;
}

const ImagenDk* RenderDk::CompaneraSombraCoches(bool capaz, uint32_t ps) {
  if (sm_virtual_) {
    const auto it = resueltas_.find(sm_mundo_);
    const bool mundo = it != resueltas_.end() && it->second.escrita;
    if (!sm_virtual_valida_ || !capaz || !mundo) {
      ++sm_lecturas_incapaces_;
      SombraMinimoDiferencia(!sm_virtual_valida_ ? "se muestrea la textura de los coches solos y la del mundo ya es de "
                                                   "otro ciclo (el dato es el pixel shader)"
                             : !capaz ? "un pixel shader sin tfetch2DSombraMin muestrea la textura de los coches solos "
                                        "(el dato es su numero)"
                                      : "no esta la textura del mundo (el dato es el pixel shader)",
                             ps);
      return nullptr;
    }
    ++sm_lecturas_minimo_;
    return &it->second.imagen;
  }
  if (sm_estado_ != kSmLibre) {
    ++sm_lecturas_a_destiempo_;
    SombraMinimoNoApto("la textura de los coches se muestrea entre las dos resoluciones (el dato es el pixel shader)",
                       ps);
  }
  if (!capaz) {
    ++sm_lecturas_incapaces_;
    SombraMinimoNoApto("un pixel shader sin tfetch2DSombraMin muestrea la textura de los coches (el dato es su numero)",
                       ps);
    return nullptr;
  }
  const auto it = resueltas_.find(sm_coches_);
  if (!sm_encendido_ || sm_fase_ == kSmApagada || it == resueltas_.end() || !it->second.escrita) {
    ++sm_lecturas_normales_;
    return nullptr;
  }
  ++sm_lecturas_si_misma_;  // the minimum with itself: the variants with the bit already exist when applying starts
  return &it->second.imagen;
}

// ---- Read-back of small resolved textures (the game's exposure)

void RenderDk::LeerResuelta(const RegistrosCopia& reg, const ImagenDk& imagen, int32_t x0, int32_t y0, uint32_t dx,
                            uint32_t dy, uint32_t ancho, uint32_t alto) {
  const int32_t maximo = REXCVAR_GET(nfsmw_nativo_leer_resueltas_texels);
  if (maximo <= 0 || uint64_t(ancho) * alto > uint64_t(maximo) || imagen.formato != DkImageFormat_RGBA8_Unorm) {
    return;
  }
  LecturasRanura& l = lecturas_[trabajo_ % kRanuras];
  const uint32_t bytes = ancho * alto * 4;
  if (l.usados + bytes > kBytesLecturaRanura) {
    if (lecturas_sin_sitio_++ == 0) {
      REXLOG_WARN("[deko3d] lecturas de vuelta: no caben mas en la ranura ({} KB); el juego vera la anterior",
                  kBytesLecturaRanura >> 10);
    }
    return;
  }
  const uint32_t offset = uint32_t(trabajo_ % kRanuras) * kBytesLecturaRanura + l.usados;
  l.usados += (bytes + 255) & ~255u;
  dkMemBlockFlushCpuCache(lectura_bloque_, offset, bytes);  // nothing of it stays in the CPU's cache
  const DkImageView vista = VistaCompleta(imagen.imagen);
  const DkImageRect rect = {dx, dy, 0, ancho, alto, 1};
  const DkCopyBuf destino = {lectura_gpu_ + offset, ancho * 4, ancho * 4 * alto};
  // A transfer like the resolve: the copy engine runs them in order, and CerrarTrabajo waits for it before the fence.
  AntesDeTransferir();
  dkCmdBufCopyImageToBuffer(nucleo_.comandos(), &vista, &rect, &destino, 0);
  l.pendientes.push_back({offset, reg.rb_copy_dest_base, x0, y0, ancho, alto, reg.rb_copy_dest_pitch & 0x3FFF,
                          (reg.rb_copy_dest_pitch >> 16) & 0x3FFF, reg.rb_copy_dest_info});
  if (lecturas_hechas_++ == 0) {
    REXLOG_INFO("[deko3d] lectura de vuelta de texturas resueltas de hasta {} texels (la primera: {:08X}, {}x{})",
                maximo, reg.rb_copy_dest_base, ancho, alto);
  }
}

// Loaded with its fetch constant (GpuSwap per word and R8G8B8A8), each texel must give the same channels as the
// resolved texture on the GPU: (B, G, R, A) with copy_dest_swap and (R, G, B, A) without it. As the Vulkan path.
void RenderDk::EscribirLecturas(uint32_t ranura) {
  LecturasRanura& l = lecturas_[ranura];
  if (l.pendientes.empty()) {
    l.usados = 0;
    return;
  }
  uint8_t* const fisica = memoria_->TranslatePhysical(0);
  const auto& tabla = TablaMosaico2DTexel4();
  for (const LecturaDk& p : l.pendientes) {
    dkMemBlockFlushCpuCache(lectura_bloque_, p.offset, p.ancho * p.alto * 4);  // what the GPU wrote, not the cache
    const uint8_t* const datos = lectura_cpu_ + p.offset;
    const bool intercambio = (p.info >> 24) & 0x1;
    const uint32_t orden_copia = p.info & 0x7;  // Endian128: 0-3 as xenos::Endian
    const auto orden = orden_copia <= 3 ? static_cast<xenos::Endian>(orden_copia) : xenos::Endian::k8in32;
    // Each texel is a permutation of its 4 bytes (R/B swap plus GpuSwap), computed once with marked bytes.
    const uint32_t permutacion = xenos::GpuSwap(intercambio ? uint32_t(0x03000102) : uint32_t(0x03020100), orden);
    const uint8_t b0 = uint8_t(permutacion), b1 = uint8_t(permutacion >> 8), b2 = uint8_t(permutacion >> 16),
                  b3 = uint8_t(permutacion >> 24);
    const uint64_t base = uint64_t(p.base & 0x1FFFFFFF);
    const uint64_t baldosas_por_fila = ((p.pitch + 31) & ~uint32_t(31)) >> 5;
    for (uint32_t j = 0; j < p.alto; ++j) {
      const uint32_t ty = uint32_t(p.y0) + j;
      if (p.alto_destino && ty >= p.alto_destino) {
        break;
      }
      const uint64_t fila = base + ((uint64_t(ty >> 5) * baldosas_por_fila) << 12);
      const uint16_t* const local = tabla.data() + size_t(ty & 31) * 32;
      const uint8_t* s = datos + size_t(j) * p.ancho * 4;
      for (uint32_t i = 0; i < p.ancho; ++i, s += 4) {
        const uint32_t tx = uint32_t(p.x0) + i;
        if (tx >= p.pitch) {
          break;
        }
        const uint64_t direccion = fila + (uint64_t(tx >> 5) << 12) + local[tx & 31];
        if (direccion + 4 > 0x20000000) {
          continue;
        }
        const uint8_t t0 = s[b0], t1 = s[b1], t2 = s[b2], t3 = s[b3];
        uint8_t* const d = fisica + direccion;
        d[0] = t0;
        d[1] = t1;
        d[2] = t2;
        d[3] = t3;
      }
    }
    ++lecturas_escritas_;
  }
  l.pendientes.clear();
  l.usados = 0;
}

void RenderDk::EscribirLecturasTerminadas() {
  // Oldest work first: a later copy to the same address must be the one that stays.
  std::array<uint32_t, kRanuras> orden;
  for (uint32_t ranura = 0; ranura < kRanuras; ++ranura) {
    orden[ranura] = ranura;
  }
  std::sort(orden.begin(), orden.end(),
            [this](uint32_t a, uint32_t b) { return lecturas_[a].trabajo < lecturas_[b].trabajo; });
  for (const uint32_t ranura : orden) {
    LecturasRanura& l = lecturas_[ranura];
    if (l.pendientes.empty()) {
      continue;
    }
    // The open work's are not submitted yet: its slot's fence is still the previous use's.
    if ((nucleo_.TrabajoAbierto() && l.trabajo == trabajo_) || !nucleo_.TrabajoTerminado(l.trabajo)) {
      break;  // a newer one must not be written before this one
    }
    EscribirLecturas(ranura);
  }
  EscribirOclusionTerminadas();
}

void RenderDk::EscribirOclusion(uint32_t ranura) {
  if (ranura >= oclusion_ranuras_.size()) {
    return;
  }
  OclusionRanura& o = oclusion_ranuras_[ranura];
  if (o.pendientes.empty() || !oclusion_bloque_ || !oclusion_cpu_) {
    o.pendientes.clear();
    o.usados = 0;
    return;
  }
  const uint32_t offset_ranura = ranura * kBytesOclusionRanura;
  dkMemBlockFlushCpuCache(oclusion_bloque_, offset_ranura, o.usados * 32);
  const uint32_t kQueryFinished = rex::byte_swap(0xFFFFFEEDu);
  for (const PendienteOclusion& p : o.pendientes) {
    const uint8_t* par = oclusion_cpu_ + offset_ranura + p.indice * 32;
    uint64_t s0 = 0, s1 = 0;
    std::memcpy(&s0, par, sizeof(s0));
    std::memcpy(&s1, par + 16, sizeof(s1));
    const uint64_t muestras = s1 >= s0 ? (s1 - s0) : 0;
    resultados_oclusion_[p.base] = muestras;
    ++oclusion_publicadas_;
    oclusion_muestras_ += muestras;
    oclusion_max_ = std::max(oclusion_max_, muestras);
    if (muestras == 0) {
      ++oclusion_ceros_;
    }
    // In-place zero-latency update if the guest has not reused this query slot yet.
    if (memoria_ && p.base + sizeof(rex::graphics::xenos::xe_gpu_depth_sample_counts) <= kMemoriaFisica) {
      const auto git = generacion_oclusion_.find(p.base);
      if (git != generacion_oclusion_.end() && git->second == p.generacion) {
        auto* sc = memoria_->TranslatePhysical<rex::graphics::xenos::xe_gpu_depth_sample_counts*>(p.base);
        if (sc && uint32_t(sc->ZPass_A) != kQueryFinished && uint32_t(sc->ZPass_B) != kQueryFinished) {
          const uint32_t clamped = muestras > uint64_t(UINT32_MAX) ? UINT32_MAX : uint32_t(muestras);
          sc->Total_A = clamped;
          sc->ZPass_A = clamped;
        }
      }
    }
  }
  o.pendientes.clear();
  o.usados = 0;
}

void RenderDk::EscribirOclusionTerminadas() {
  if (!oclusion_bloque_) {
    return;
  }
  std::array<uint32_t, kRanuras> orden;
  for (uint32_t ranura = 0; ranura < kRanuras; ++ranura) {
    orden[ranura] = ranura;
  }
  std::sort(orden.begin(), orden.end(),
            [this](uint32_t a, uint32_t b) { return oclusion_ranuras_[a].trabajo < oclusion_ranuras_[b].trabajo; });
  for (const uint32_t ranura : orden) {
    OclusionRanura& o = oclusion_ranuras_[ranura];
    if (o.pendientes.empty()) {
      continue;
    }
    if ((nucleo_.TrabajoAbierto() && o.trabajo == trabajo_) || !nucleo_.TrabajoTerminado(o.trabajo)) {
      break;
    }
    EscribirOclusion(ranura);
  }
}

void RenderDk::EmpezarOclusion(uint32_t base) {
  oclusion_activa_ = {};
  if (!oclusion_bloque_ || !REXCVAR_GET(t3dotm_hardware_occlusion)) {
    return;
  }
  EscribirOclusionTerminadas();
  AsegurarTrabajo();
  const uint32_t ranura = uint32_t(trabajo_ % kRanuras);
  OclusionRanura& o = oclusion_ranuras_[ranura];
  if (o.usados >= kMaxOclusionPorRanura) {
    ++oclusion_sin_sitio_;
    return;
  }
  const uint32_t idx = o.usados;
  const DkGpuAddr addr = oclusion_gpu_ + ranura * kBytesOclusionRanura + idx * 32;
  dkCmdBufReportCounter(nucleo_.comandos(), DkCounter_SamplesPassed, addr);
  oclusion_activa_ = {true, base, trabajo_, ranura, idx, 0};
}

bool RenderDk::TerminarOclusion(uint32_t base, uint64_t& muestras) {
  muestras = 0;
  if (!oclusion_bloque_ || !REXCVAR_GET(t3dotm_hardware_occlusion)) {
    oclusion_activa_ = {};
    return false;
  }
  EscribirOclusionTerminadas();
  const uint32_t gen = ++generacion_oclusion_[base];
  if (oclusion_activa_.valida && oclusion_activa_.base == base && oclusion_activa_.trabajo == trabajo_ &&
      nucleo_.TrabajoAbierto() && oclusion_activa_.dibujos > 0) {
    const uint32_t ranura = oclusion_activa_.ranura;
    const uint32_t idx = oclusion_activa_.indice;
    const DkGpuAddr addr = oclusion_gpu_ + ranura * kBytesOclusionRanura + idx * 32 + 16;
    dkCmdBufReportCounter(nucleo_.comandos(), DkCounter_SamplesPassed, addr);
    oclusion_ranuras_[ranura].pendientes.push_back({base, gen, idx});
    ++oclusion_ranuras_[ranura].usados;
    ++oclusion_tramos_;
  }
  oclusion_activa_ = {};
  const auto it = resultados_oclusion_.find(base);
  if (it == resultados_oclusion_.end()) {
    return false;
  }
  muestras = it->second;
  return true;
}

// ---- Output

void RenderDk::RampaGamma(const std::array<std::array<uint16_t, 3>, 256>& rampa) {
  rampa_juego_ = rampa;
  RecalcularRampa();
}

// The output table: the game's ramp followed by the menu's post-processing, exactly as the Vulkan path computes it
// (nfsmw_nativo_destinos.cpp, RecalcularRampa, where the order is explained).
void RenderDk::RecalcularRampa() {
  const rex::x360::PostProcess p =
      version_posproceso_ == UINT64_MAX ? rex::x360::PostProcess{} : hooks_.Posproceso();
  graduacion_ = p.activo && (p.saturacion != 1.0f || p.vibracion != 0.0f || p.vineta > 0.0f || p.lineas > 0.0f);
  const float tinte[3] = {p.tinte_r, p.tinte_g, p.tinte_b};
  const float inversa_gamma = p.gamma > 0.0f ? 1.0f / p.gamma : 1.0f;
  for (uint32_t i = 0; i < 256; ++i) {
    for (uint32_t c = 0; c < 3; ++c) {
      float x = float(rampa_juego_[i][c] & 0x3FF) / 1023.0f;
      if (p.activo) {
        x += c == 0 ? p.temperatura * 0.10f : c == 2 ? -p.temperatura * 0.10f : 0.0f;
        x += p.brillo;
        x = (x - 0.5f) * p.contraste + 0.5f;
        x = x + (x * tinte[c] - x) * p.tinte;
        if (!graduacion_) {
          x = std::clamp(std::pow(std::max(x, 0.0001f), inversa_gamma), 0.0f, 1.0f);
        }
      }
      rampa_valores_[i * 4 + c] = x;
    }
    rampa_valores_[i * 4 + 3] = 1.0f;
  }
  const size_t extra = 256 * 4;
  rampa_valores_[extra] = p.saturacion;
  rampa_valores_[extra + 1] = p.vibracion;
  rampa_valores_[extra + 2] = inversa_gamma;
  rampa_valores_[extra + 3] = 0.0f;
  rampa_valores_[extra + 4] = p.vineta;
  rampa_valores_[extra + 5] = p.lineas;
  rampa_valores_[extra + 6] = 0.0f;
  rampa_valores_[extra + 7] = 0.0f;
  rampa_subir_ = true;
}

bool RenderDk::CrearShadersSalida() {
  const deko::Compilador::Resultado vs = compilador_.Compilar(true, kVsSalida);
  vs_salida_valido_ = vs.ok && nucleo_.CargarShader(vs_salida_, vs.dksh, "salida (vertices)");
  if (!vs_salida_valido_) {
    REXLOG_ERROR("[deko3d] no se pudo compilar el vertex shader de la salida: {}", vs.log);
  }
  const deko::Compilador::Resultado color = compilador_.Compilar(false, kFsCopiaColor);
  fs_copia_color_valido_ = color.ok && nucleo_.CargarShader(fs_copia_color_, color.dksh, "copia de color");
  const deko::Compilador::Resultado z = compilador_.Compilar(false, kFsCopiaProfundidad);
  fs_copia_profundidad_valido_ = z.ok && nucleo_.CargarShader(fs_copia_profundidad_, z.dksh, "copia de profundidad");
  if (!fs_copia_color_valido_ || !fs_copia_profundidad_valido_) {
    REXLOG_ERROR("[deko3d] no se pudieron compilar las copias en el motor 3D ({} / {}): se copia con el motor de copias",
                 color.log, z.log);
  }
  return vs_salida_valido_ && ShaderRampa(kRampaExacta) != nullptr;
}

const DkShader* RenderDk::ShaderRampa(uint32_t variante) {
  variante &= 7;
  if (rampas_[variante]) {
    return rampas_[variante].get();
  }
  if (rampas_intentadas_[variante]) {
    return nullptr;
  }
  rampas_intentadas_[variante] = true;
  std::string glsl = "#version 460\n";
  glsl += (variante & kRampaExacta) ? "#define EXACTA 1\n" : "#define EXACTA 0\n";
  glsl += (variante & kRampaGraduacion) ? "#define GRADUACION 1\n" : "#define GRADUACION 0\n";
  glsl += (variante & kRampaFxaa) ? "#define FXAA 1\n" : "#define FXAA 0\n";
  glsl += rampa_gamma_ ? "#define RAMPA 1\n" : "#define RAMPA 0\n";
  glsl += kFsRampa;
  const uint64_t inicio = deko::AhoraNs();
  const deko::Compilador::Resultado r = compilador_.Compilar(false, glsl);
  auto shader = std::make_unique<DkShader>();
  if (!r.ok || !nucleo_.CargarShader(*shader, r.dksh, "salida (rampa)")) {
    REXLOG_ERROR("[deko3d] no se pudo compilar la variante {} del pixel shader de la salida: {}", variante, r.log);
    return nullptr;
  }
  REXLOG_INFO("[deko3d] salida: variante {} (exacta {}, graduacion {}, FXAA {}) compilada en {:.1f} ms", variante,
              (variante & kRampaExacta) != 0, (variante & kRampaGraduacion) != 0, (variante & kRampaFxaa) != 0,
              double(deko::AhoraNs() - inicio) / 1e6);
  rampas_[variante] = std::move(shader);
  return rampas_[variante].get();
}

bool RenderDk::PintarSalida(DkImage& salida, uint32_t ancho_salida, uint32_t alto_salida, const ImagenDk& origen,
                            uint32_t ancho, uint32_t alto) {
  AsegurarTrabajo();
  EmitirCieloPendiente();
  AntesDe3D();
  MarcarGpu(kGpuOtros);  // the output pass
  // The menu's post-processing, if it changed (an atomic counter; the cvars are only read then).
  const uint64_t version = hooks_.VersionPosproceso();
  if (version != version_posproceso_) {
    version_posproceso_ = version;
    RecalcularRampa();
  }
  const bool exacta = ancho_salida == ancho && alto_salida == alto;
  const bool fxaa = hooks_.Fxaa();
  if (fxaa != fxaa_anotado_) {
    fxaa_anotado_ = fxaa;
    REXLOG_INFO("[deko3d] antialiasing en la salida: {}", fxaa ? "FXAA" : "ninguno");
  }
  const DkShader* fs = ShaderRampa((exacta ? kRampaExacta : 0) | (graduacion_ ? kRampaGraduacion : 0) |
                                   (fxaa ? kRampaFxaa : 0));
  if (!fs) {
    fs = ShaderRampa(kRampaExacta);
  }
  if (!fs || !vs_salida_valido_) {
    return false;
  }
  // The ramp's texture, created once and uploaded in the pre-list when it changes (the game's ramp, the menu).
  if (!rampa_tabla_.viva &&
      !CrearImagen(rampa_tabla_, DkImageType_2D, DkImageFormat_RGBA32_Float, 256, 1, 1, 1, 0, "tabla de la rampa")) {
    return false;
  }
  if (rampa_subir_) {
    const deko::Subida datos = Reservar(256 * 16, 256);
    if (!datos) {
      return false;
    }
    std::memcpy(datos.cpu, rampa_valores_.data(), 256 * 16);
    DkImageView vista_tabla;
    dkImageViewDefaults(&vista_tabla, &rampa_tabla_.imagen);
    const DkCopyBuf desde = {datos.gpu, 256 * 16, 256 * 16};
    const DkImageRect rect = {0, 0, 0, 256, 1, 1};
    dkCmdBufCopyBufferToImage(nucleo_.ComandosPrevios(), &desde, &vista_tabla, &rect, 0);
    rampa_subir_ = false;
  }
  const deko::Subida ubo = Reservar(kBytesUboRampa, DK_UNIFORM_BUF_ALIGNMENT);
  if (!ubo) {
    return false;
  }
  const int32_t desplazamiento[4] = {0, 0, 0, 0};
  const float inverso[4] = {1.0f / float(std::max(ancho, 1u)), 1.0f / float(std::max(alto, 1u)), 0.0f, 0.0f};
  std::memcpy(ubo.cpu, rampa_valores_.data() + 256 * 4, 8 * sizeof(float));  // mezcla, efectos
  std::memcpy(ubo.cpu + 32, desplazamiento, sizeof(desplazamiento));
  std::memcpy(ubo.cpu + 48, inverso, sizeof(inverso));
  const uint32_t ranura = VistaDe(origen, 0x688 /* RGBA */, 0x688);
  const uint32_t ranura_tabla = VistaDe(rampa_tabla_, 0x688, 0x688);
  DkCmdBuf cmd = nucleo_.comandos();
  // The presenter may still be sampling this image from its previous paint (rex/ui/deko3d/presentador.h).
  dkCmdBufBarrier(cmd, DkBarrier_Fragments, DkInvalidateFlags_Image);
  const DkImageView vista = VistaCompleta(salida);
  dkCmdBufBindRenderTarget(cmd, &vista, nullptr);
  const DkViewport vp = {0.0f, 0.0f, float(ancho_salida), float(alto_salida), 0.0f, 1.0f};
  const DkScissor tijera = {0, 0, ancho_salida, alto_salida};
  dkCmdBufSetViewports(cmd, 0, &vp, 1);
  static const DkViewportSwizzle kIdentidad = {DkSwizzle_PositiveX, DkSwizzle_PositiveY, DkSwizzle_PositiveZ,
                                                DkSwizzle_PositiveW};
  dkCmdBufSetViewportSwizzles(cmd, 0, &kIdentidad, 1);
  dkCmdBufSetScissors(cmd, 0, &tijera, 1);
  DkRasterizerState rs;
  dkRasterizerStateDefaults(&rs);
  rs.cullMode = DkFace_None;
  DkColorState cs;
  dkColorStateDefaults(&cs);
  DkColorWriteState cws;
  dkColorWriteStateDefaults(&cws);
  DkDepthStencilState ds;
  dkDepthStencilStateDefaults(&ds);
  ds.depthTestEnable = false;
  ds.depthWriteEnable = false;
  dkCmdBufBindRasterizerState(cmd, &rs);
  dkCmdBufBindColorState(cmd, &cs);
  dkCmdBufBindColorWriteState(cmd, &cws);
  dkCmdBufBindDepthStencilState(cmd, &ds);
  dkCmdBufBindVtxAttribState(cmd, nullptr, 0);
  dkCmdBufBindVtxBufferState(cmd, nullptr, 0);
  const DkShader* shaders[2] = {&vs_salida_, fs};
  dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, shaders, 2);
  dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 0, ubo.gpu, kBytesUboRampa);
  dkCmdBufBindTexture(cmd, DkStage_Fragment, 0, dkMakeTextureHandle(ranura, 0));
  dkCmdBufBindTexture(cmd, DkStage_Fragment, 1, dkMakeTextureHandle(ranura_tabla, 0));
  dkCmdBufDraw(cmd, DkPrimitive_Triangles, 3, 1, 0, 0);
  OlvidarEstado();
  return true;
}

bool RenderDk::Presentar(rex::ui::Presenter* presentador, const TexturaSwap& swap, uint32_t ancho, uint32_t alto) {
  RexSwitchPerfCount(0);  // the profiler's "juego N fps"
  const uint64_t ahora = deko::AhoraNs();
  if (ultimo_swap_ns_) {
    const double ms = double(ahora - ultimo_swap_ns_) / 1e6;
    const uint32_t cubeta = ms < 15.0    ? 0
                            : ms < 18.0  ? 1
                            : ms < 25.0  ? 2
                            : ms < 30.0  ? 3
                            : ms < 36.0  ? 4
                            : ms < 50.0  ? 5
                            : ms < 60.0  ? 6
                            : ms < 75.0  ? 7
                            : ms < 100.0 ? 8
                            : ms < 150.0 ? 9
                                         : 10;
    ++cubetas_swap_[cubeta];
    peor_swap_ms_ = std::max(peor_swap_ms_, ms);
    hooks_.Latido(ms);
  }
  ultimo_swap_ns_ = ahora;
  RecogerCompilaciones();
  AsegurarTrabajo();
  bool pintado = false;
  bool llamada = false;
  const uint32_t base = (swap.dword[1] & 0xFFFFF000) & 0x1FFFFFFF;
  ultimo_frontal_ = base;  // nfsmw_nativo_frontal_perezoso: the next resolve here may go to the Swap directly
  // The front buffer is still in its render target (and the texture was not written): painted from there.
  const bool desde_destino = frontal_.pendiente && frontal_.base == base;
  const ImagenDk* origen = desde_destino ? frontal_.destino : TexturaResuelta(base);
  const ImagenDk* origen_exacto = origen;
  if (!origen && !desde_destino) {
    // Fallback: the Swap's frontbuffer address matched no resolved texture. Some titles (e.g. Halo 3) present
    // from an address the Swap's fetch constant does not point at, so the exact lookup finds nothing and the
    // screen stays black even though a frame was resolved. Show the most-recently written resolved frame
    // instead. Titles whose frontbuffer base matches a resolve (NFS) find origen above and never reach this.
    uint32_t mejor_version = 0;
    for (auto& par : resueltas_) {
      if (par.second.escrita && par.second.imagen.version >= mejor_version) {
        mejor_version = par.second.imagen.version;
        origen = &par.second.imagen;
      }
    }
  }
  const uint32_t ancho_origen = desde_destino ? frontal_.ancho : (origen ? origen->ancho : 0);
  const uint32_t alto_origen = desde_destino ? frontal_.alto : (origen ? origen->alto : 0);
  struct PpmCandidato {
    const char* etiqueta;
    uint32_t offset, ancho, alto;
    DkImageFormat formato;
  };
  PpmCandidato ppm_candidatos[8]{};
  uint32_t ppm_candidatos_n = 0, ppm_candidatos_bytes = 0;
  bool depth_pendiente = false;
  // v83: the 96x54 centre crop cannot see the car tail lights (lower-left of the screen). v85: also capture the first
  // post targets so the white wedge can be localized to a stage. v86: the wedge of the 13:41 run is already in 3D5g2
  // at frame 5520 and everything at/after 3D5 stays byte-identical while 3C2 and 1E1g3 keep changing; capture the
  // bright-pass and bloom targets too to see where the chain stops updating.
  // 0 = 3C2 scene, 1 = final, 2 = 1E1 format 3, 3 = 3D5 format 2, 4 = 2D0 format 0, 5 = 1E1 format 12.
  // v92: 6 = resolved 190A0000 (1040x592 HDR scene, what 3D5f2's tex0 is), 7 = resolved 18CC0000 (1040x592
  // RGB10A2). In v91 the raw 3C2 top viewport is normal at the wedge (1920) but the resolved-target centre crops are
  // wedge-bright (R190A 219 vs 3C2 centre 11); capture both resolved images in full to see if the resolve is wrong.
  struct ProbeFull {
    DkMemBlock bloque = nullptr;
    uint32_t w = 0, h = 0, capacidad = 0;
    DkImageFormat fmt = DkImageFormat_RGBA8_Unorm;
  };
  static ProbeFull probe_full[9];
  static const char* const probe_full_nombres[9] = {"3C2full",    "FINALfull",  "D1E1g3full",   "D3D5g2full",
                                                    "D2D0g0full", "D1E1g12full", "R190Afull", "R18CCfull",
                                                    "R18F4full"};
  bool probe_full_pendiente[9] = {};
  // v61 bring-up: every 120th frame sample the final source and every color render target whose host format
  // FrameProbe can read (RGBA8, RGBA16F, RGB10A2). The old 0x3C2/190A0000-only probes missed the gameplay
  // targets: a new 1E1 formato 2 (RGB10A2) target appears when gameplay starts, and 190A0000 alternates
  // between format 7 (RGB10A2) and 32 (RGBA16F) twice per frame, so the end-of-frame sample only saw 32.
  if (REXCVAR_GET(t3dotm_debug_probes) && fotograma_ != 0 && (fotograma_ % 120) == 0) {
    auto sample = [&](const char* stage, const ImagenDk& img) {
      if (!probe_.WantsSample(fotograma_, img.formato, img.ancho, img.alto)) {
        return;
      }
      auto cmd = nucleo_.comandos();
      dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
      probe_.Record(nucleo_, stage, img.imagen, img.formato, 0, 0, img.ancho, img.alto);
      dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
    };
    if (origen) sample("final", *origen);
    REXLOG_INFO("T3DOTM probe final-source: swapbase {:08X} exact={} desde_destino={} origen={}x{} fmt={}",
                base, origen_exacto != nullptr, desde_destino, origen ? origen->ancho : 0,
                origen ? origen->alto : 0, origen ? uint32_t(origen->formato) : 0u);
    for (const auto& par : probe_dibujos_por_pase_) {
      const uint64_t k = par.first;
      REXLOG_INFO("T3DOTM frame {} pass C0={:03X}f{} D={:03X}f{} pitch={} mask={:04X} draws={}", fotograma_,
                  uint32_t(k & 0xFFF), uint32_t((k >> 12) & 0xF), uint32_t((k >> 16) & 0xFFF),
                  uint32_t((k >> 28) & 0x1), uint32_t((k >> 32) & 0x3FFF), uint32_t((k >> 46) & 0xFFFF),
                  par.second);
    }
    probe_dibujos_por_pase_.clear();
    if (auto it = destinos_.find((uint64_t(0x3C2) << 20) | (uint64_t(3) << 16) | 1040u); it != destinos_.end()) {
      REXLOG_INFO("T3DOTM frame {} 3C2-serie: {}", fotograma_, it->second.serie);
    }
    char nombre[48];
    for (const auto& par : destinos_) {
      const ImagenDk& img = par.second;
      if (img.ancho < 8 || img.alto < 8) {
        continue;
      }
      if (img.formato != DkImageFormat_RGBA8_Unorm && img.formato != DkImageFormat_RGBA16_Float &&
          img.formato != DkImageFormat_RGB10A2_Unorm && img.formato != DkImageFormat_RGBA16_Snorm &&
          img.formato != DkImageFormat_RGBA16_Unorm) {
        continue;
      }
      const uint32_t base = uint32_t(par.first >> 20) & 0xFFF;
      const uint32_t formato = uint32_t(par.first >> 16) & 0xF;
      std::snprintf(nombre, sizeof(nombre), "D%03Xg%u_%u", base, formato, img.ancho);
      sample(nombre, img);
    }
    for (const auto& par : resueltas_) {
      const Resuelta& r = par.second;
      if (!r.escrita ||
          !((r.imagen.ancho == 1040 && r.imagen.alto == 592) ||
            (r.imagen.ancho == 1280 && r.imagen.alto == 720))) {
        continue;
      }
      std::snprintf(nombre, sizeof(nombre), "R%08Xg%u", par.first, r.formato_guest);
      sample(nombre, r.imagen);
    }
    if (probe_ppm_capturas_ < 100) {
      constexpr uint32_t kCandW = 96, kCandH = 54, kCandSlot = kCandW * kCandH * 8;
      if (!probe_ppm_) {
        probe_ppm_ = nucleo_.CrearBloqueLectura(8 * kCandSlot, "T3DOTM probe ppm candidates");
      }
      if (probe_ppm_) {
        auto programar = [&](const char* etiqueta, const ImagenDk& img) {
          if (ppm_candidatos_n >= 8 || img.ancho < kCandW || img.alto < kCandH) {
            return;
          }
          const uint32_t bpp = img.formato == DkImageFormat_RGBA16_Float ? 8u : 4u;
          const uint32_t offset = ppm_candidatos_n * kCandSlot;
          const uint32_t bytes = kCandW * kCandH * bpp;
          DkImageView view;
          dkImageViewDefaults(&view, &img.imagen);
          const DkImageRect rect{(img.ancho - kCandW) / 2, (img.alto - kCandH) / 2, 0, kCandW, kCandH, 1};
          const DkCopyBuf output{dkMemBlockGetGpuAddr(probe_ppm_) + offset, kCandW * bpp, bytes};
          auto cmd = nucleo_.comandos();
          dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
          dkCmdBufCopyImageToBuffer(cmd, &view, &rect, &output, 0);
          dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
          ppm_candidatos[ppm_candidatos_n++] = {etiqueta, offset, kCandW, kCandH, img.formato};
          ppm_candidatos_bytes = std::max(ppm_candidatos_bytes, offset + bytes);
        };
        if (auto it = destinos_.find((uint64_t(0x3C2) << 20) | (uint64_t(3) << 16) | 1040u);
            it != destinos_.end()) {
          programar("D3C2g3", it->second);
        }
        if (origen) {
          programar("FINAL", *origen);
        }
        if (auto it = destinos_.find((uint64_t(0x3D5) << 20) | (uint64_t(2) << 16) | 1040u);
            it != destinos_.end()) {
          programar("D3D5g2", it->second);
        }
        if (auto it = destinos_.find((uint64_t(0x1E1) << 20) | (uint64_t(12) << 16) | 1040u);
            it != destinos_.end()) {
          programar("D1E1g12", it->second);
        }
        if (auto it = destinos_.find((uint64_t(0x2D0) << 20) | 1280u); it != destinos_.end()) {
          programar("D2D0g0", it->second);
        }
        // v93: resolved target addresses change between runs (v91: 190A/18CC, v92: 190B/18CD), so find the
        // 1040x592 HDR (guest 32) and its separate RGB10A2 (guest 7) companion by dimension and guest format.
        const Resuelta* probe_res_hdr = nullptr;
        const Resuelta* probe_res_r10 = nullptr;
        for (const auto& kv : resueltas_) {
          const Resuelta& r = kv.second;
          if (!r.escrita || r.imagen.ancho != 1040 || r.imagen.alto != 592) {
            continue;
          }
          if (r.formato_guest == 32 && !probe_res_hdr) {
            probe_res_hdr = &r;
          } else if (r.formato_guest == 7 && !probe_res_r10) {
            probe_res_r10 = &r;
          }
        }
        if (probe_res_r10) {
          programar("R18CC0000", probe_res_r10->imagen);
        }
        if (probe_res_hdr) {
          programar("R190A0000", probe_res_hdr->imagen);
        }
        if (auto it = resueltas_.find(0x10882000u); it != resueltas_.end() && it->second.escrita) {
          programar("R10882000", it->second.imagen);
        }
        auto programar_ancho = [&](uint32_t indice, const ImagenDk& img) {
          if (!img.ancho || !img.alto) {
            return;
          }
          const uint32_t bpp = img.formato == DkImageFormat_RGBA16_Float ? 8u : 4u;
          const uint32_t bytes = img.ancho * img.alto * bpp;
          ProbeFull& t = probe_full[indice];
          if (t.capacidad < bytes) {
            t.bloque = nucleo_.CrearBloqueLectura(bytes, "T3DOTM full frame probe");
            t.capacidad = t.bloque ? bytes : 0;
            REXLOG_INFO("T3DOTM full probe block {}: {}x{} fmt {} bpp {} bytes {} ok {}", probe_full_nombres[indice],
                        img.ancho, img.alto, uint32_t(img.formato), bpp, bytes, t.bloque != nullptr);
          }
          if (!t.bloque) {
            return;
          }
          DkImageView view;
          dkImageViewDefaults(&view, &img.imagen);
          const DkImageRect rect{0, 0, 0, img.ancho, img.alto, 1};
          const DkCopyBuf output{dkMemBlockGetGpuAddr(t.bloque), img.ancho * bpp, bytes};
          auto cmd = nucleo_.comandos();
          dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
          dkCmdBufCopyImageToBuffer(cmd, &view, &rect, &output, 0);
          dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
          t.w = img.ancho;
          t.h = img.alto;
          t.fmt = img.formato;
          probe_full_pendiente[indice] = true;
        };
        if (auto it = destinos_.find((uint64_t(0x3C2) << 20) | (uint64_t(3) << 16) | 1040u);
            it != destinos_.end()) {
          programar_ancho(0, it->second);
        }
        if (origen) {
          programar_ancho(1, *origen);
        }
        if (auto it = destinos_.find((uint64_t(0x1E1) << 20) | (uint64_t(3) << 16) | 1040u);
            it != destinos_.end()) {
          programar_ancho(2, it->second);
        }
        if (auto it = destinos_.find((uint64_t(0x3D5) << 20) | (uint64_t(2) << 16) | 1040u);
            it != destinos_.end()) {
          programar_ancho(3, it->second);
        }
        if (auto it = destinos_.find((uint64_t(0x2D0) << 20) | 1280u); it != destinos_.end()) {
          programar_ancho(4, it->second);
        }
        if (auto it = destinos_.find((uint64_t(0x1E1) << 20) | (uint64_t(12) << 16) | 1040u);
            it != destinos_.end()) {
          programar_ancho(5, it->second);
        }
        const Resuelta* probe_res_hdr_full = nullptr;
        const Resuelta* probe_res_r10_full = nullptr;
        for (const auto& kv : resueltas_) {
          const Resuelta& r = kv.second;
          if (!r.escrita || r.imagen.ancho != 1040 || r.imagen.alto != 592) {
            continue;
          }
          if (r.formato_guest == 32 && !probe_res_hdr_full) {
            probe_res_hdr_full = &r;
          } else if (r.formato_guest == 7 && !probe_res_r10_full) {
            probe_res_r10_full = &r;
          }
        }
        if (probe_res_hdr_full) {
          programar_ancho(6, probe_res_hdr_full->imagen);
        }
        if (probe_res_r10_full) {
          programar_ancho(7, probe_res_r10_full->imagen);
        }
        // v227: 18F40000 is the 520x296 RGBA8 resolve of EDRAM base 45A (the bloom mip chain) that the
        // VS DCB1 material group samples as S0.  Capture it to distinguish a black input from a black PS result.
        if (auto it = resueltas_.find(0x18F40000u); it != resueltas_.end() && it->second.escrita) {
          programar_ancho(8, it->second.imagen);
        }
      }
    }
    if (auto it = profundidades_.find((uint64_t(1) << 16) | 1040u); it != profundidades_.end()) {
      const ImagenDk& depth = it->second;
      if (!probe_depth_) {
        probe_depth_ = nucleo_.CrearBloqueLectura(3 * 8 * 8 * 4, "T3DOTM probe depth");
      }
      if (probe_depth_) {
        DkImageView view;
        dkImageViewDefaults(&view, &depth.imagen);
        for (uint32_t p = 0; p < 3; ++p) {
          const uint32_t x = (1040 - 8) * (p + 1) / 4;
          const uint32_t y = (592 - 8) * (p + 1) / 4;
          const DkImageRect rect{x, y, 0, 8, 8, 1};
          const DkCopyBuf output{dkMemBlockGetGpuAddr(probe_depth_) + p * 256, 8 * 4, 8 * 8 * 4};
          auto cmd = nucleo_.comandos();
          dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
          dkCmdBufCopyImageToBuffer(cmd, &view, &rect, &output, 0);
          dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
        }
        depth_pendiente = true;
      }
    }
  }
  if (!origen) {
    Rechazar(4, "Swap sin textura resuelta");
  } else if (presentador) {
    const uint32_t w = std::min(ancho ? ancho : ancho_origen, ancho_origen);
    const uint32_t h = std::min(alto ? alto : alto_origen, alto_origen);
    presentador->RefreshGuestOutput(w, h, 1280, 720, [&](rex::ui::Presenter::GuestOutputRefreshContext& c) {
      llamada = true;
      auto& contexto = static_cast<ContextoSalidaDeko3d&>(c);
      contexto.SetIs8bpc(true);
      const ImagenDk* fuente = origen;
      if (desde_destino) {
        // From the target only texel for texel at the same size (it is taller than the front buffer); otherwise, or
        // with FXAA, the copy is made now and painted as always.
        if (hooks_.Fxaa() || contexto.ancho() != w || contexto.alto() != h) {
          MaterializarFrontal();
          fuente = TexturaResuelta(base);
        } else {
          frontal_.pendiente = false;
          frontal_obsoleta_ = base;
        }
      }
      pintado = fuente && PintarSalida(contexto.imagen(), contexto.ancho(), contexto.alto(), *fuente, w, h);
      CerrarTrabajo();  // submitted before returning, as RefreshGuestOutput requires
      return pintado;
    });
  }
  if (!llamada) {
    CerrarTrabajo();
  }
  if (probe_pase_activo_) {
    probe_.EndDraw(nucleo_);
    probe_pase_activo_ = 0;
  }
  probe_.Report(nucleo_, fotograma_);
  if (ppm_candidatos_n) {
    dkMemBlockFlushCpuCache(probe_ppm_, 0, ppm_candidatos_bytes);
    const auto* data = static_cast<const uint8_t*>(dkMemBlockGetCpuAddr(probe_ppm_));
    for (uint32_t i = 0; i < ppm_candidatos_n; ++i) {
      const PpmCandidato& p = ppm_candidatos[i];
      const uint32_t bpp = p.formato == DkImageFormat_RGBA16_Float ? 8u : 4u;
      std::vector<uint8_t> rgb(size_t(p.ancho) * p.alto * 3);
      for (uint32_t y = 0; y < p.alto; ++y) {
        for (uint32_t x = 0; x < p.ancho; ++x) {
          const uint8_t* pixel = data + p.offset + (size_t(y) * p.ancho + x) * bpp;
          for (uint32_t c = 0; c < 3; ++c) {
            uint8_t v = 0;
            if (p.formato == DkImageFormat_RGBA16_Float) {
              uint16_t h;
              std::memcpy(&h, pixel + c * 2, 2);
              const float f = rex::xenos_half_to_float(h);
              v = f > 0.0f ? uint8_t(std::sqrt(std::min(f, 1.0f)) * 255.0f) : 0;
            } else if (p.formato == DkImageFormat_RGB10A2_Unorm) {
              uint32_t packed;
              std::memcpy(&packed, pixel, 4);
              v = uint8_t(packed >> (c * 10 + 2));
            } else {
              v = pixel[c];
            }
            rgb[(size_t(y) * p.ancho + x) * 3 + c] = v;
          }
        }
      }
      const auto path = rex::filesystem::GetExecutableFolder() / "logs" /
                        fmt::format("t3dotm-v71-{}-f{}.ppm", p.etiqueta, fotograma_);
      std::ofstream out(path, std::ios::binary);
      out << "P6\n" << p.ancho << ' ' << p.alto << "\n255\n";
      out.write(reinterpret_cast<const char*>(rgb.data()), std::streamsize(rgb.size()));
      out.close();
      if (out) {
        REXLOG_INFO("T3DOTM probe saved {} ({}x{} center crop)", path.filename().string(), p.ancho, p.alto);
      } else {
        REXLOG_WARN("T3DOTM probe could not save {}", path.string());
      }
    }
    ++probe_ppm_capturas_;
  }
  bool probe_full_alguna = false;
  for (const bool p : probe_full_pendiente) {
    probe_full_alguna |= p;
  }
  if (probe_full_alguna) {
    nucleo_.EsperarGpu();
    auto escribir_ancho = [&](uint32_t indice) {
      const ProbeFull& t = probe_full[indice];
      DkMemBlock bloque = t.bloque;
      uint32_t w = t.w, h = t.h;
      DkImageFormat fmt = t.fmt;
      const uint32_t bpp = fmt == DkImageFormat_RGBA16_Float ? 8u : 4u;
      dkMemBlockFlushCpuCache(bloque, 0, w * h * bpp);
      const auto* data = static_cast<const uint8_t*>(dkMemBlockGetCpuAddr(bloque));
      const uint32_t dw = w / 4, dh = h / 4;
      std::vector<uint8_t> rgb(size_t(dw) * dh * 3);
      for (uint32_t y = 0; y < dh; ++y) {
        for (uint32_t x = 0; x < dw; ++x) {
          for (uint32_t c = 0; c < 3; ++c) {
            uint32_t sum = 0;
            for (uint32_t sy = 0; sy < 4; ++sy) {
              for (uint32_t sx = 0; sx < 4; ++sx) {
                const uint8_t* pixel = data + ((size_t(y * 4 + sy) * w) + x * 4 + sx) * bpp;
                uint8_t v = 0;
                if (fmt == DkImageFormat_RGBA16_Float) {
                  uint16_t half;
                  std::memcpy(&half, pixel + c * 2, 2);
                  const float f = rex::xenos_half_to_float(half);
                  v = f > 0.0f ? uint8_t(std::sqrt(std::min(f, 1.0f)) * 255.0f) : 0;
                } else if (fmt == DkImageFormat_RGB10A2_Unorm) {
                  uint32_t packed;
                  std::memcpy(&packed, pixel, 4);
                  v = uint8_t(packed >> (c * 10 + 2));
                } else {
                  v = pixel[c];
                }
                sum += v;
              }
            }
            rgb[(size_t(y) * dw + x) * 3 + c] = uint8_t(sum / 16);
          }
        }
      }
      const auto path = rex::filesystem::GetExecutableFolder() / "logs" /
                        fmt::format("t3dotm-v85-{}-f{}.ppm", probe_full_nombres[indice], fotograma_);
      std::ofstream out(path, std::ios::binary);
      out << "P6\n" << dw << ' ' << dh << "\n255\n";
      out.write(reinterpret_cast<const char*>(rgb.data()), std::streamsize(rgb.size()));
      out.close();
      if (out) {
        REXLOG_INFO("T3DOTM probe saved {} ({}x{} downscale of {}x{})", path.filename().string(), dw, dh, w, h);
      } else {
        REXLOG_WARN("T3DOTM probe could not save {}", path.string());
      }
    };
    for (uint32_t i = 0; i < std::size(probe_full_pendiente); ++i) {
      if (probe_full_pendiente[i]) {
        escribir_ancho(i);
      }
    }
  }
  if (probe_s0_pendiente_) {
    nucleo_.EsperarGpu();
    const uint32_t w = probe_s0_w_, h = probe_s0_h_;
    dkMemBlockFlushCpuCache(probe_s0_full_, 0, w * h * 4);
    const auto* data = static_cast<const uint8_t*>(dkMemBlockGetCpuAddr(probe_s0_full_));
    std::vector<uint8_t> rgb(size_t(w) * h * 3);
    for (uint32_t i = 0; i < w * h; ++i) {
      rgb[i * 3 + 0] = data[i * 4 + 0];
      rgb[i * 3 + 1] = data[i * 4 + 1];
      rgb[i * 3 + 2] = data[i * 4 + 2];
    }
    const auto path = rex::filesystem::GetExecutableFolder() / "logs" /
                      fmt::format("t3dotm-v85-R18F4S0full-f{}.ppm", probe_s0_frame_);
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << w << ' ' << h << "\n255\n";
    out.write(reinterpret_cast<const char*>(rgb.data()), std::streamsize(rgb.size()));
    out.close();
    if (out) {
      REXLOG_INFO("T3DOTM probe saved {} ({}x{} full S0 RGBA8)", path.filename().string(), w, h);
    } else {
      REXLOG_WARN("T3DOTM probe could not save {}", path.string());
    }
    probe_s0_pendiente_ = false;
  }
  if (depth_pendiente) {
    dkMemBlockFlushCpuCache(probe_depth_, 0, 3 * 8 * 8 * 4);
    const auto* d = static_cast<const uint32_t*>(dkMemBlockGetCpuAddr(probe_depth_));
    for (uint32_t p = 0; p < 3; ++p) {
      uint32_t mn = 0xFFFFFFFFu, mx = 0, nz = 0;
      for (uint32_t i = 0; i < 64; ++i) {
        const uint32_t v = d[p * 64 + i];
        mn = std::min(mn, v);
        mx = std::max(mx, v);
        nz += v != 0;
      }
      REXLOG_INFO("T3DOTM frame {} depth-readback p{}: min {:08X} max {:08X} nonzero {}/64 sample0 {:08X} sample1 {:08X}",
                  fotograma_, p, mn, mx, nz, d[p * 64], d[p * 64 + 1]);
    }
  }
  // v75: the game never issues a depth clear through RB_COPY_CONTROL. v210: Transformers reuses several
  // scene depth targets with different pitches/formats, not only the NFSMW 1040 target. Clearing only
  // (fmt 1, pitch 1040) leaves the others with the nearest depth of previous cameras/frames; the next
  // frame then rejects background geometry and models (the "black layer"). Clear every base-000 scene
  // depth target. Shadow/effect depth maps use other bases and keep their existing lifetime.
  for (auto& [clave, z] : profundidades_) {
    if ((clave >> 20) != 0 || !z.viva) {
      continue;
    }
    z.borrado_z = 0.0f;
    z.borrado_estencil = 0;
    z.borrado_pendiente = true;
  }
  if (REXCVAR_GET(t3dotm_debug_probes) && fotograma_ != 0 && (fotograma_ % 120) == 0) {
    uint32_t base_zero = 0;
    for (const auto& [clave, z] : profundidades_) {
      if ((clave >> 20) == 0 && z.viva) {
        ++base_zero;
      }
    }
    REXLOG_INFO("T3DOTM frame {} end-frame depth-clear: {} base-000 scene depth targets, z 0.0",
                fotograma_, base_zero);
  }
  ++fotograma_;
  geometria_.NuevoFotograma(fotograma_);
  PerfilAlCambiarDeFotograma();
  if (pintado) {
    ++presentados_;
  }
  EscribirLecturasTerminadas();
  CerrarFotogramaDeLaGuardiaDelCielo();
  SoltarTexturasSiHaceFalta();
  GuardarCacheSiHaceFalta(false);
  InformePeriodico();
  return pintado;
}

// ---- The DKSH cache file and the report

void RenderDk::GuardarCacheSiHaceFalta(bool ya) {
  const uint64_t ahora = deko::AhoraNs();
  if (!cache_sucia_ || (!ya && ahora - cache_guardada_ns_ < 20'000'000'000ull)) {
    return;
  }
  cache_sucia_ = false;
  cache_guardada_ns_ = ahora;
  // Serialized here (the ring thread owns the cache), written on another thread: ~2 MB to the SD card would be a
  // stutter.
  auto datos = std::make_shared<std::vector<uint8_t>>(cache_.Serializar());
  const size_t entradas = cache_.size();
  auto escribir = [datos, entradas] {
    std::error_code error;
    const std::filesystem::path ruta = RutaCache();
    std::filesystem::create_directories(ruta.parent_path(), error);
    const std::filesystem::path temporal = ruta.string() + ".tmp";
    {
      std::ofstream f(temporal, std::ios::binary | std::ios::trunc);
      f.write(reinterpret_cast<const char*>(datos->data()), std::streamsize(datos->size()));
      if (!f) {
        REXLOG_WARN("[deko3d] no se pudo escribir {}", temporal.string());
        return;
      }
    }
    std::filesystem::rename(temporal, ruta, error);
    if (error) {
      std::filesystem::remove(ruta, error);
      std::filesystem::rename(temporal, ruta, error);
    }
    REXLOG_INFO("[deko3d] cache de DKSH guardada: {} entradas, {} KB", entradas, datos->size() >> 10);
  };
  // One write at a time, on a thread that is joined, never detached: libnx has no pthread_detach, and
  // std::thread::detach() throws (std::system_error, "Function not implemented") and ends the process.
  if (guardando_.joinable()) {
    guardando_.join();  // the previous one, 20 s or more ago
  }
  if (ya) {
    escribir();
  } else {
    guardando_ = std::thread(escribir);
  }
}

void RenderDk::InformePeriodico() {
  const uint64_t ahora = deko::AhoraNs();
  auto tomar = [&] {
    informe_ns_ = ahora;
    informe_dibujos_ = dibujados_;
    informe_fotogramas_ = fotograma_;
    informe_copias_ = copias_;
    informe_borrados_ = borrados_ + borrados_profundidad_;
    informe_barreras_ = barreras_;
    informe_creadas_ = texturas_creadas_;
    informe_subidas_ = texturas_subidas_;
    informe_bytes_subidos_ = bytes_subidos_;
    informe_ns_grabando_ = ns_grabando_;
    informe_lecturas_ = lecturas_escritas_;
    informe_gpu_ns_ = gpu_ns_;
    informe_gpu_trabajos_ = gpu_trabajos_;
    informe_espera_ns_ = nucleo_.NsEsperandoValla();
    informe_saltados_ = borrados_saltados_;
    informe_z_temprana_ = dibujos_z_temprana_;
    informe_categorias_ = gpu_categorias_ns_;
    informe_etapas_ = ns_etapas_;
    informe_dedupe_bytes_ = dedupe_.bytes_ahorrados();
    informe_intercambios_ = intercambios_;
    informe_restauraciones_ = restauraciones_;
    informe_cubos_ = cubos_refrescados_;
    informe_cielos_ = cielo_aplazados_;
    informe_copias_3d_ = copias_3d_;
    informe_barreras_fragmentos_ = barreras_fragmentos_;
    informe_frontales_ = frontales_ahorrados_;
    informe_bandas_ = bandas_completadas_;
    informe_registros_empujados_ = registros_empujados_;
    informe_empujes_ = empujes_;
    informe_geometria_ = geometria_.estadisticas();
    informe_bytes_huella_ = bytes_huella_;
    informe_bytes_ahorrados_muestra_ = bytes_ahorrados_muestra_;
    informe_muestras_aciertos_ = muestras_aciertos_;
    informe_huellas_aplazadas_ = huellas_aplazadas_;
    informe_texturas_reusadas_ = texturas_reusadas_;
  };
  if (!informe_ns_) {
    tomar();
    return;
  }
  if (ahora - informe_ns_ < 10'000'000'000ull) {
    return;
  }
  // Everything per frame or per interval, except the totals marked as such.
  const double segundos = double(ahora - informe_ns_) / 1e9;
  const double fotogramas = std::max(1.0, double(fotograma_ - informe_fotogramas_));
  const uint64_t dibujos = dibujados_ - informe_dibujos_;
  const deko::EstadisticasNucleo n = nucleo_.TomarEstadisticas();
  X360_INFORME(
      "[deko3d] ultimos {:.0f} s: {:.1f} fotogramas/s, {:.0f} dibujos por fotograma ({} rechazados en total); GPU "
      "{:.2f} ms por fotograma ({} trabajos medidos); por fotograma: {:.1f} copias, {:.1f} borrados, {:.1f} barreras de transferencia, {:.2f} MB de subida (vertices, "
      "indices, constantes, texturas); grabar un dibujo {:.2f} us en RenderDk (sin esperas a la GPU); texturas: {} vivas ({} MB), {} creadas "
      "y {} subidas ({} MB) en el intervalo; lecturas de vuelta al invitado {}; {} trabajos, {} cambios de ranura por "
      "subida llena en total, comandos max {} KB; imagenes {} MB en {} trozos; shaders: {} de la cache, {} compilados "
      "en el acto, {} en segundo plano (en total)",
      segundos, fotogramas / segundos, double(dibujos) / fotogramas, rechazados_,
      double(gpu_ns_ - informe_gpu_ns_) / 1e6 / fotogramas, gpu_trabajos_ - informe_gpu_trabajos_,
      double(copias_ - informe_copias_) / fotogramas,
      double(borrados_ + borrados_profundidad_ - informe_borrados_) / fotogramas,
      double(barreras_ - informe_barreras_) / fotogramas,
      n.trabajos ? double(n.bytes_subida) / fotogramas / 1048576.0 : 0.0,
      dibujos ? double(ns_grabando_ - informe_ns_grabando_) / double(dibujos) / 1000.0 : 0.0, texturas_.size(),
      bytes_texturas_ >> 20, texturas_creadas_ - informe_creadas_, texturas_subidas_ - informe_subidas_,
      (bytes_subidos_ - informe_bytes_subidos_) >> 20, lecturas_escritas_ - informe_lecturas_, n.trabajos,
      cambios_ranura_, n.bytes_comandos_max >> 10, n.bytes_imagenes >> 20, n.trozos_imagenes, aciertos_cache_,
      compilados_en_el_acto_, compilados_en_fondo_);
  const auto ms = [&](uint32_t c) { return double(gpu_categorias_ns_[c] - informe_categorias_[c]) / 1e6 / fotogramas; };
  X360_INFORME(
      "[deko3d] por fotograma: GPU sombras {:.2f} ms, escena {:.2f}, reflejo {:.2f}, 320 {:.2f}, menores {:.2f}, copias "
      "{:.2f}, borrados {:.2f}, resto {:.2f}, escena sin profundidad {:.2f}, GPU parada entre trabajos {:.2f}; el anillo "
      "espero a la GPU {:.2f} ms; borrados saltados {:.1f}; dibujos con Z temprana {:.0f}",
      ms(kGpuSombras), ms(kGpuEscena), ms(kGpuReflejo), ms(kGpu320), ms(kGpuMenores), ms(kGpuCopias), ms(kGpuBorrados),
      ms(kGpuOtros), ms(kGpuEscenaSinProfundidad), ms(kGpuHuecoEntreTrabajos),
      double(nucleo_.NsEsperandoValla() - informe_espera_ns_) / 1e6 / fotogramas,
      double(borrados_saltados_ - informe_saltados_) / fotogramas,
      double(dibujos_z_temprana_ - informe_z_temprana_) / fotogramas);
  const auto us = [&](uint32_t e) { return dibujos ? double(ns_etapas_[e] - informe_etapas_[e]) / double(dibujos) / 1e3 : 0.0; };
  static constexpr const char* kFasesSm[3] = {"mirando", "APLICANDO", "apagada"};
  X360_INFORME(
      "[deko3d] por fotograma: {:.2f} intercambios en vez de copias, {:.2f} restauraciones, {:.2f} cubos con caras "
      "resueltas, {:.2f} cielos aplazados (guardia {}), {:.2f} MB de vertices sin copiar (repetidos en el trabajo); "
      "sombra por minimo: fase {}, {} ciclos ({} limpios seguidos, {} aplicados), {} diferencias; por dibujo en el "
      "anillo: preparar {:.2f} us, texturas {:.2f}, estado {:.2f}, vertices {:.2f}, indices {:.2f}, constantes y dibujo "
      "{:.2f}",
      double(intercambios_ - informe_intercambios_) / fotogramas,
      double(restauraciones_ - informe_restauraciones_) / fotogramas,
      double(cubos_refrescados_ - informe_cubos_) / fotogramas, double(cielo_aplazados_ - informe_cielos_) / fotogramas,
      cielo_guardia_ == kCieloAplazando ? "superada" : cielo_guardia_ == kCieloDescartado ? "descartada" : "mirando",
      double(dedupe_.bytes_ahorrados() - informe_dedupe_bytes_) / 1048576.0 / fotogramas, kFasesSm[sm_fase_ % 3],
      sm_ciclos_, sm_limpios_seguidos_, sm_ciclos_aplicados_, sm_diferencias_, us(0), us(1), us(2), us(3), us(4), us(5));
  X360_INFORME(
      "[deko3d] por fotograma: {:.1f} copias en el motor 3D, {:.1f} barreras de fragmentos, {:.2f} frontales pintados "
      "desde su destino sin copiar ({} copiados en total, {}), {:.2f} bandas borradas; constantes por diferencias: "
      "{:.1f} registros y {:.1f} empujes por dibujo",
      double(copias_3d_ - informe_copias_3d_) / fotogramas,
      double(barreras_fragmentos_ - informe_barreras_fragmentos_) / fotogramas,
      double(frontales_ahorrados_ - informe_frontales_) / fotogramas, frontales_copiados_,
      frontal_apagado_ ? "APAGADO por una lectura tardia" : "activo", double(bandas_completadas_ - informe_bandas_) / fotogramas,
      dibujos ? double(registros_empujados_ - informe_registros_empujados_) / double(dibujos) : 0.0,
      dibujos ? double(empujes_ - informe_empujes_) / double(dibujos) : 0.0);
  X360_INFORME(
      "[deko3d] comprobacion de texturas: por fotograma {:.2f} MB leidos para sus huellas, {:.2f} MB ahorrados por "
      "muestreo ({:.1f} recomprobaciones solo con la muestra), {:.1f} aplazadas por el presupuesto; muestreo {} ({} "
      "con las dos huellas, {} muestras distintas en total); {:.0f} % de los dibujos reusan las texturas del anterior",
      double(bytes_huella_ - informe_bytes_huella_) / 1048576.0 / fotogramas,
      double(bytes_ahorrados_muestra_ - informe_bytes_ahorrados_muestra_) / 1048576.0 / fotogramas,
      double(muestras_aciertos_ - informe_muestras_aciertos_) / fotogramas,
      double(huellas_aplazadas_ - informe_huellas_aplazadas_) / fotogramas,
      muestreo_huellas_ > 0 ? "activo" : muestreo_huellas_ == 0 ? "APAGADO" : "sin empezar", muestras_comprobadas_,
      muestras_distintas_, dibujos ? 100.0 * double(texturas_reusadas_ - informe_texturas_reusadas_) / double(dibujos) : 0.0);
  if (geometria_.activo()) {
    const deko::AlmacenGeometria::Estadisticas& g = geometria_.estadisticas();
    const deko::AlmacenGeometria::Estadisticas& a = informe_geometria_;
    const auto mb = [&](uint64_t ahora_b, uint64_t antes_b) { return double(ahora_b - antes_b) / 1048576.0 / fotogramas; };
    X360_INFORME(
        "[deko3d] geometria entre fotogramas: por fotograma {:.2f} MB sin copiar ({:.0f} de {:.0f} consultas), {:.2f} MB "
        "con huella, {:.3f} MB guardados ({:.1f} rangos), {:.1f} cambios, {:.1f} al anillo sin huella (cambiantes); "
        "{} MB de {} usados, {} rangos conocidos; {} desalojos, {} sin sitio, {} colisiones (en el intervalo); "
        "muestreo {}: {:.0f} comprobaciones por muestra por fotograma, {} desacuerdos en total",
        mb(g.bytes_aciertos, a.bytes_aciertos), double(g.aciertos - a.aciertos) / fotogramas,
        double(g.consultas - a.consultas) / fotogramas, mb(g.bytes_huella, a.bytes_huella),
        mb(g.bytes_admitidos, a.bytes_admitidos), double(g.admitidas - a.admitidas) / fotogramas,
        double(g.cambios - a.cambios) / fotogramas, double(g.volatiles - a.volatiles) / fotogramas,
        geometria_.bytes_usados() >> 20, geometria_.bytes_total() >> 20, geometria_.entradas(),
        g.desalojos - a.desalojos, g.sin_sitio - a.sin_sitio, g.colisiones - a.colisiones,
        geometria_.muestreo() ? (g.muestreos > 20000 ? "activo" : "con la guardia") : "APAGADO",
        double(g.muestreos - a.muestreos) / fotogramas, g.desacuerdos);
  }
  {
    // Rejections by cause (whole session): the five biggest, to see what is holding draws back.
    std::vector<std::pair<uint64_t, uint32_t>> causas;
    causas.reserve(causas_.size());
    for (const auto& [causa, veces] : causas_) {
      if (veces) {
        causas.emplace_back(veces, causa);
      }
    }
    std::sort(causas.begin(), causas.end(), [](const auto& a, const auto& b) {
      return a.first != b.first ? a.first > b.first : a.second < b.second;
    });
    std::string texto;
    for (size_t i = 0; i < causas.size() && i < 5; ++i) {
      if (i) {
        texto += ", ";
      }
      texto += fmt::format("causa {} x {}", causas[i].second, causas[i].first);
    }
    X360_INFORME("[deko3d] rechazos por causa (top 5 de {} causas, {} rechazos): {}", causas.size(), rechazados_,
                 texto.empty() ? "ninguno" : texto);
    if (oclusion_tramos_ || oclusion_publicadas_) {
      X360_INFORME("[deko3d] oclusion hardware: {} tramos medidos, {} publicadas ({} ocultas=0 muestras, {:.0f}% "
                   "descartadas), {} en tabla, {} sin sitio",
                   oclusion_tramos_, oclusion_publicadas_, oclusion_ceros_,
                   oclusion_publicadas_ ? 100.0 * double(oclusion_ceros_) / double(oclusion_publicadas_) : 0.0,
                   resultados_oclusion_.size(), oclusion_sin_sitio_);
    }
  }
  tomar();
}

// ---- The GPU profile by draw (nfsmw_dk_perfil_gpu_s)

void RenderDk::PerfilAlCambiarDeFotograma() {
  if (!perfil_bloque_) {
    return;
  }
  if (perfilando_) {
    // The profiled frame ended: its works are read once the GPU has done them.
    perfilando_ = false;
    perfil_pendiente_ = !perfil_marcas_.empty();
  }
  if (perfil_pendiente_) {
    // Its last work is submitted (the frame closed it); its fence then is its own. Not while it is still the one
    // being recorded.
    if ((nucleo_.TrabajoAbierto() && perfil_trabajo_ == trabajo_) || !nucleo_.TrabajoTerminado(perfil_trabajo_)) {
      return;
    }
    InformeDelPerfil();
    perfil_pendiente_ = false;
    perfil_marcas_.clear();
  }
  const uint64_t ahora = deko::AhoraNs();
  if (ahora - perfil_ns_ >= uint64_t(REXCVAR_GET(nfsmw_dk_perfil_gpu_s)) * 1'000'000'000ull) {
    perfil_ns_ = ahora;
    perfilando_ = true;
    perfil_fotograma_ = fotograma_;
    perfil_marcas_.clear();
  }
}

void RenderDk::InformeDelPerfil() {
  dkMemBlockFlushCpuCache(perfil_bloque_, 0, uint32_t(perfil_marcas_.size()) * 32);
  static constexpr const char* kCategorias[kGpuCategorias] = {"otros",   "sombras", "escena",  "reflejo",
                                                              "320",     "menores", "copias",  "borrados",
                                                              "escena sin Z", "hueco"};
  struct Suma {
    double ns = 0;
    uint32_t dibujos = 0;
    uint64_t vertices = 0;
  };
  struct Pase {
    Suma suma;
    uint32_t categoria = 0, ancho = 0, alto = 0, orden = 0;
    uint64_t color = 0, profundidad = 0;
  };
  std::unordered_map<uint64_t, Pase> pases;
  std::unordered_map<const DkShader*, Suma> por_ps, por_vs;
  std::array<Suma, kGpuCategorias> por_categoria{};
  double total = 0;
  for (size_t i = 0; i < perfil_marcas_.size(); ++i) {
    uint64_t t0 = 0, t1 = 0;
    std::memcpy(&t0, perfil_cpu_ + i * 32 + 8, sizeof(t0));
    std::memcpy(&t1, perfil_cpu_ + i * 32 + 24, sizeof(t1));
    const double ns = t1 >= t0 ? double(t1 - t0) * deko::kNsPorUnidadGpu : 0.0;
    const MarcaPerfil& m = perfil_marcas_[i];
    if (m.repeticion) {
      continue;  // the repeat test's extra copy: not part of the frame
    }
    total += ns;
    auto sumar = [&](Suma& s) {
      s.ns += ns;
      ++s.dibujos;
      s.vertices += m.vertices;
    };
    auto [pase, nuevo] = pases.try_emplace(m.pase);
    if (nuevo) {
      pase->second.categoria = m.categoria;
      pase->second.ancho = m.ancho;
      pase->second.alto = m.alto;
      pase->second.color = m.color;
      pase->second.profundidad = m.profundidad;
      pase->second.orden = uint32_t(pases.size());
    }
    sumar(pase->second.suma);
    sumar(por_ps[m.ps]);
    sumar(por_vs[m.vs]);
    sumar(por_categoria[std::min<uint32_t>(m.categoria, kGpuCategorias - 1)]);
  }
  std::string categorias;
  for (uint32_t c = 0; c < kGpuCategorias; ++c) {
    if (por_categoria[c].dibujos) {
      categorias += fmt::format("{}{} {:.2f} ms en {} dibujos", categorias.empty() ? "" : ", ", kCategorias[c],
                                por_categoria[c].ns / 1e6, por_categoria[c].dibujos);
    }
  }
  REXLOG_INFO("[deko3d] perfil GPU del fotograma {}: {} dibujos medidos uno a uno, {:.2f} ms dentro de los dibujos "
              "({} pases); por categoria: {}",
              perfil_fotograma_, perfil_marcas_.size(), total / 1e6, pases.size(), categorias);
  // The passes that cost most, in frame order within the top.
  std::vector<const Pase*> orden_pases;
  for (const auto& [serie, pase] : pases) {
    orden_pases.push_back(&pase);
  }
  std::sort(orden_pases.begin(), orden_pases.end(), [](const Pase* a, const Pase* b) { return a->suma.ns > b->suma.ns; });
  for (size_t i = 0; i < std::min<size_t>(orden_pases.size(), 12); ++i) {
    const Pase& p = *orden_pases[i];
    REXLOG_INFO("[deko3d] perfil GPU: pase {} del fotograma ({}, {}x{}, color {:016X}, Z {:016X}): {:.2f} ms, {} "
                "dibujos, {} vertices o indices",
                p.orden, kCategorias[std::min<uint32_t>(p.categoria, kGpuCategorias - 1)], p.ancho, p.alto, p.color,
                p.profundidad, p.suma.ns / 1e6, p.suma.dibujos, p.suma.vertices);
  }
  // The most expensive single draws, with what decides their cost (pixels, textures). The extra copies of the repeat
  // test follow their draw in the marks: listed with it, not on their own.
  auto ms_de = [&](size_t i) {
    uint64_t t0 = 0, t1 = 0;
    std::memcpy(&t0, perfil_cpu_ + i * 32 + 8, sizeof(t0));
    std::memcpy(&t1, perfil_cpu_ + i * 32 + 24, sizeof(t1));
    return t1 >= t0 ? double(t1 - t0) * deko::kNsPorUnidadGpu / 1e6 : 0.0;
  };
  std::vector<std::pair<double, size_t>> dibujos;
  for (size_t i = 0; i < perfil_marcas_.size(); ++i) {
    if (!perfil_marcas_[i].repeticion) {
      dibujos.emplace_back(ms_de(i), i);
    }
  }
  std::sort(dibujos.begin(), dibujos.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  static constexpr const char* kVeces[5] = {"", "otra vez igual", "con el sampler 0", "con texturas vacias de 1x1",
                                            "escribiendo solo el destino 0"};
  for (size_t k = 0; k < std::min<size_t>(dibujos.size(), 8); ++k) {
    const size_t i = dibujos[k].second;
    const MarcaPerfil& m = perfil_marcas_[i];
    const auto it = datos_shaders_.find(m.ps);
    std::string pruebas;
    for (size_t j = i + 1; j < perfil_marcas_.size() && perfil_marcas_[j].repeticion; ++j) {
      pruebas += fmt::format("; {} {:.2f} ms", kVeces[std::min<uint32_t>(perfil_marcas_[j].repeticion, 4)], ms_de(j));
    }
    REXLOG_INFO("[deko3d] perfil GPU: dibujo {} ({:.2f} ms): PS {:016X} (n{}), pase {} {}x{}, viewport {:.0f}x{:.0f}, "
                "tijera {}x{}, mascaras {:04X}, RB_DEPTHCONTROL {:08X}, {} vertices o indices; {} texturas, la primera "
                "{}x{} formato {} sampler {}{}",
                i, dibujos[k].first, it != datos_shaders_.end() ? it->second.huella : 0,
                it != datos_shaders_.end() ? it->second.numero : 0,
                kCategorias[std::min<uint32_t>(m.categoria, kGpuCategorias - 1)], m.ancho, m.alto, m.vp_ancho,
                m.vp_alto, m.tijera_ancho, m.tijera_alto, m.mascaras, m.profundidad_control, m.vertices, m.texturas,
                m.tex_ancho, m.tex_alto, m.tex_formato, m.tex_sampler, pruebas);
  }
  auto shaders = [&](const std::unordered_map<const DkShader*, Suma>& mapa, const char* que, size_t cuantos) {
    std::vector<std::pair<const DkShader*, Suma>> lista(mapa.begin(), mapa.end());
    std::sort(lista.begin(), lista.end(), [](const auto& a, const auto& b) { return a.second.ns > b.second.ns; });
    for (size_t i = 0; i < std::min(lista.size(), cuantos); ++i) {
      const auto& [shader, suma] = lista[i];
      const auto it = datos_shaders_.find(shader);
      const DatosShaderDk d = it != datos_shaders_.end() ? it->second : DatosShaderDk{};
      REXLOG_INFO("[deko3d] perfil GPU: {} {:016X} (n{}, espec {:08X}, variante {:X}): {:.2f} ms en {} dibujos ({:.1f} "
                  "us por dibujo, {} vertices o indices); uam: {} registros, {} bytes de codigo, scratch {}",
                  que, d.huella, d.numero, d.espec, d.variante, suma.ns / 1e6, suma.dibujos,
                  suma.dibujos ? suma.ns / 1e3 / suma.dibujos : 0.0, suma.vertices, d.registros, d.bytes_codigo,
                  d.scratch);
    }
  };
  shaders(por_ps, "PS", 15);
  shaders(por_vs, "VS", 6);
}

// ---- Statistics for the system's report

void RenderDk::EstadisticasOclusion(uint64_t valores[5]) const {
  valores[0] = oclusion_tramos_;
  valores[1] = oclusion_sin_sitio_;
  valores[2] = oclusion_publicadas_;
  valores[3] = oclusion_muestras_;
  valores[4] = oclusion_max_;
}

EstadisticasDibujos RenderDk::EstadisticasDeDibujos() const {
  EstadisticasDibujos e;
  e.dibujados = dibujados_;
  e.rechazados = rechazados_;
  e.texturas = texturas_.size();
  e.subidas_textura = texturas_subidas_;
  e.megas_texturas = bytes_texturas_ >> 20;
  for (const auto& [causa, veces] : causas_) {
    e.causas.emplace_back(causa, veces);
  }
  std::sort(e.causas.begin(), e.causas.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  return e;
}

void RenderDk::Estadisticas(uint64_t& copias, uint64_t& borrados, uint64_t& presentados, uint64_t& rechazos) const {
  copias = copias_;
  borrados = borrados_;
  presentados = presentados_;
  rechazos = rechazados_;
}

void RenderDk::TiempoGpu(uint64_t& nanosegundos, uint64_t& trabajos) const {
  nanosegundos = gpu_ns_;
  trabajos = gpu_trabajos_;
}
void RenderDk::EsperasGpu(uint64_t& veces, uint64_t& nanosegundos) const { veces = nanosegundos = 0; }
void RenderDk::CosteGrabar(uint64_t coste[6]) const { std::fill(coste, coste + 6, 0); }
void RenderDk::EstadisticasPipeline(std::array<uint64_t, kGpuCategorias>& fragmentos,
                                    std::array<uint64_t, kGpuCategorias>& vertices,
                                    std::array<uint64_t, kGpuCategorias>& primitivas) const {
  fragmentos.fill(0);
  vertices.fill(0);
  primitivas.fill(0);
}
void RenderDk::CopiasPorTamano(std::array<uint64_t, 4>& copias, std::array<uint64_t, 4>& pixeles) const {
  copias.fill(0);
  pixeles.fill(0);
}
void RenderDk::EstadisticasPorShader(std::vector<uint64_t>& fragmentos, std::vector<uint64_t>& dibujos,
                                     uint64_t& fotogramas) const {
  fragmentos.clear();
  dibujos.clear();
  fotogramas = 0;
}
void RenderDk::IntervalosEntreSwaps(std::array<uint64_t, kCubetasSwap>& cubetas, uint64_t& solapes,
                                    double& peor_ms) const {
  cubetas = cubetas_swap_;
  solapes = 0;
  peor_ms = peor_swap_ms_;
}
void RenderDk::CostePresentar(uint64_t coste[12]) const { std::fill(coste, coste + 12, 0); }

std::unique_ptr<DestinosNativos> CrearDestinosDeko3d(deko::ProveedorDeko3d* proveedor, rex::memory::Memory* memoria,
                                                    rex::x360::RenderHooks& hooks) {
  if (!proveedor) {
    return nullptr;
  }
  return std::make_unique<RenderDk>(*proveedor, memoria, hooks);
}

}  // namespace rex::x360
