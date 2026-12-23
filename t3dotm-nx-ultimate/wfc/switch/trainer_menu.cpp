#include "trainer_menu.h"

#include "gamehan_font_16px_hei.h"
#include "trainer_state.h"

#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/imgui_drawer.h>

#include <imgui.h>

#if defined(__SWITCH__)
#include <switch.h>
#endif

namespace {

// Textos de la interfaz del trainer. Hay dos idiomas: chino si la consola esta
// configurada en chino (simplificado o tradicional), ingles para cualquier otro
// idioma y como respaldo. Solo afecta a este menu; el resto de overlays del SDK
// no se toca.
struct T3dotmTrainerTextos {
  const char* titulo;  // incluye el ##id oculto de ImGui
  const char* atajo;
  const char* pie;
  const char* opciones[3];
};

constexpr T3dotmTrainerTextos kTextos[] = {
    // 0: ingles (por defecto y para cualquier idioma no chino)
    {
        "T3DOTM Trainer##t3dotm-trainer",
        "L + R + L3 + R3: open / close",
        "D-Pad: move   A: toggle",
        {"God Mode", "No Reload", "Inf Nands"},
    },
    // 1: chino (simplificado y tradicional)
    {
        "T3DOTM 修改器##t3dotm-trainer",
        "L + R + L3 + R3：打开 / 关闭",
        "方向键：移动   A：开 / 关",
        {"无敌模式", "无需换弹", "无限手雷"},
    },
};

constexpr int kTextoIngles = 0;
constexpr int kTextoChino = 1;

// Idioma del menu: chino solo para SetLanguage_ZHCN, SetLanguage_ZHTW,
// SetLanguage_ZHHANS y SetLanguage_ZHHANT; el resto (incluido SetLanguage_ES)
// cae a ingles. Se consulta una vez al abrir el menu, en el hilo de UI.
// setInitialize() abre el servicio de ajustes de libnx y setExit() lo cierra
// siempre que se haya abierto. Si algo falla (servicio, lectura del codigo o
// setMakeLanguage) se queda el ingles y no se propaga ningun error: el menu
// se abre igual.
int T3dotmTrainerIdiomaDelSistema() {
#if defined(__SWITCH__)
  if (R_FAILED(setInitialize())) {
    REXLOG_WARN("T3DOTM trainer: setInitialize() failed; menu in English");
    return kTextoIngles;
  }
  u64 codigo = 0;
  SetLanguage idioma = SetLanguage_ENUS;
  Result rc = setGetSystemLanguage(&codigo);
  if (R_SUCCEEDED(rc)) {
    rc = setMakeLanguage(codigo, &idioma);
  }
  int texto = kTextoIngles;
  if (R_SUCCEEDED(rc)) {
    switch (idioma) {
      case SetLanguage_ZHCN:
      case SetLanguage_ZHTW:
      case SetLanguage_ZHHANS:
      case SetLanguage_ZHHANT:
        texto = kTextoChino;
        break;
      default:
        break;
    }
  } else {
    REXLOG_WARN("T3DOTM trainer: no se pudo leer el idioma del sistema (0x{:08X}); menu en ingles",
                rc);
  }
  setExit();
  return texto;
#else
  return kTextoIngles;
#endif
}

// Fuente propia del menu: GameHanFont-16px-hei.ttf incrustada en el NRO
// (gamehan_font_16px_hei.cpp). Se registra en el atlas de ImGui desde
// OnConfigureFonts, antes de que ImGui lo construya, y solo la usa este dialogo
// con PushFont. Los demas overlays del SDK siguen con ProggyTiny.
// El puntero a la fuente y la lista de rangos de glifos tienen que seguir
// vivos mientras viva la fuente: por eso son estaticos.
ImFont* g_trainer_font = nullptr;
ImVector<ImWchar> g_trainer_font_ranges;

// Idioma del texto del menu. Si la consola esta en chino pero la fuente propia
// no se pudo cargar, se usa el ingles: la fuente por defecto del atlas (solo
// Latin) no puede dibujar los ideogramas. Con la fuente cargada se usa la
// fuente propia tanto en ingles como en chino.
int T3dotmTrainerIdiomaParaElMenu() {
  if (T3dotmTrainerIdiomaDelSistema() == kTextoChino && g_trainer_font != nullptr) {
    return kTextoChino;
  }
  return kTextoIngles;
}

struct T3dotmTrainerOpcion {
  int indice;
  int texto;  // indice dentro de T3dotmTrainerTextos::opciones
};

// Opciones visibles en el menu (Instant Kill retirado).
constexpr T3dotmTrainerOpcion kOpciones[] = {
    {kT3dotmTrainerGodMode, 0},
    {kT3dotmTrainerNoReload, 1},
    {kT3dotmTrainerInfNands, 2},
};

// Menu de casillas. Se navega con la cruceta (o el stick izquierdo) y se
// cambia cada opcion con A, como el resto de menus ImGui del SDK en Switch
// (switch_imgui_input.h traduce el mando a eventos de navegacion de ImGui).
// Cada cambio escribe el estado atomico que leen las funciones recompiladas, y
// se aplica en la siguiente llamada de la funcion, sin reiniciar ni reaplicar
// nada. Mientras el dialogo existe, ImGuiDrawer dibuja en cada frame y
// T3dotmSwitchApp retiene el mando del juego (SetActiveCallback + HasDialogs).
class T3dotmTrainerDialog final : public rex::ui::ImGuiDialog {
 public:
  explicit T3dotmTrainerDialog(rex::ui::ImGuiDrawer* drawer)
      : ImGuiDialog(drawer), textos_(&kTextos[T3dotmTrainerIdiomaParaElMenu()]) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    const T3dotmTrainerTextos& textos = *textos_;
    // Todo el dialogo (titulo, pistas, casillas y pie) con GameHanFont-16px-hei.
    // Si la fuente no se cargo, se queda la fuente por defecto del atlas.
    ImFont* const font = g_trainer_font;
    if (font != nullptr) {
      ImGui::PushFont(font, font->LegacySize);
    }
    // Centrado la primera vez que aparece; luego ImGui recuerda la posicion.
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.90f);
    if (ImGui::Begin(textos.titulo, nullptr,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
      ImGui::TextUnformatted(textos.atajo);
      ImGui::Separator();
      for (const T3dotmTrainerOpcion& opcion : kOpciones) {
        const char* nombre = textos.opciones[opcion.texto];
        bool activo = T3dotmTrainerCheatActivo(opcion.indice);
        if (ImGui::Checkbox(nombre, &activo)) {
          T3dotmTrainerCheatCambiar(opcion.indice, activo);
          REXLOG_INFO("T3DOTM trainer: {} -> {}", nombre, activo ? "ON" : "OFF");
        }
      }
      ImGui::Separator();
      ImGui::TextDisabled("%s", textos.pie);
    }
    ImGui::End();
    if (font != nullptr) {
      ImGui::PopFont();
    }
  }

 private:
  const T3dotmTrainerTextos* textos_;
};

}  // namespace

void T3dotmConfigureTrainerFonts(ImFontAtlas* atlas) {
  g_trainer_font = nullptr;
  if (atlas == nullptr) {
    REXLOG_WARN("T3DOTM trainer: ImFontAtlas nulo; el menu usara la fuente por defecto");
    return;
  }

  // ASCII imprimible (0x20-0x7E) + todos los textos chinos del menu (unos 25
  // ideogramas). No se usa GetGlyphRangesChineseFull(): el atlas solo necesita
  // estos glifos. Los textos chinos son UTF-8 y AddText los decodifica.
  static const ImWchar kAscii[] = {0x0020, 0x007E, 0};
  ImFontGlyphRangesBuilder builder;
  builder.AddRanges(kAscii);
  builder.AddText(kTextos[kTextoChino].titulo);
  builder.AddText(kTextos[kTextoChino].atajo);
  builder.AddText(kTextos[kTextoChino].pie);
  for (const char* opcion : kTextos[kTextoChino].opciones) {
    builder.AddText(opcion);
  }
  builder.BuildRanges(&g_trainer_font_ranges);

  // La fuente va incrustada en el NRO: no depende de ningun fichero en la SD.
  ImFontConfig cfg;
  cfg.OversampleH = 1;
  cfg.OversampleV = 1;
  cfg.PixelSnapH = true;
  // Los bytes son un array estatico del NRO: ImGui no debe liberarlos.
  cfg.FontDataOwnedByAtlas = false;
  ImFont* font = atlas->AddFontFromMemoryTTF(
      const_cast<unsigned char*>(g_t3dotm_gamehan_font_16px_hei),
      static_cast<int>(g_t3dotm_gamehan_font_16px_hei_size), 16.0f, &cfg,
      g_trainer_font_ranges.Data);
  if (font == nullptr) {
    REXLOG_WARN("T3DOTM trainer: no se pudo cargar la fuente incrustada GameHanFont-16px-hei; "
                "se usara la fuente por defecto");
    return;
  }
  g_trainer_font = font;
  REXLOG_INFO("T3DOTM trainer: fuente GameHanFont-16px-hei incrustada cargada ({} bytes)",
              g_t3dotm_gamehan_font_16px_hei_size);
}

std::unique_ptr<rex::ui::ImGuiDialog> T3dotmCreateTrainerDialog(rex::ui::ImGuiDrawer* drawer) {
  return std::make_unique<T3dotmTrainerDialog>(drawer);
}
