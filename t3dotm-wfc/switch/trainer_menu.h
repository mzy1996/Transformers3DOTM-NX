#pragma once
#include <memory>

struct ImFont;
struct ImFontAtlas;

namespace rex::ui {
class ImGuiDrawer;
class ImGuiDialog;
}  // namespace rex::ui

// Crea el overlay del trainer (God Mode, No Reload, Inf Nands). El llamador
// (T3dotmSwitchApp) es su dueno; al destruirlo
// se quita solo del ImGuiDrawer y deja de dibujarse.
std::unique_ptr<rex::ui::ImGuiDialog> T3dotmCreateTrainerDialog(rex::ui::ImGuiDrawer* drawer);

// Carga GameHanFont-16px-hei.ttf (junto al NRO) en el atlas de ImGui antes de
// que se construya: ASCII imprimible + los caracteres de los textos chinos del
// menu. Solo el menu del trainer usa esta fuente (PushFont); el resto de
// overlays del SDK sigue con la fuente por defecto. Se llama desde
// T3dotmSwitchApp::OnConfigureFonts. Si falta el fichero o falla, se queda la
// fuente por defecto del atlas y se registra un aviso.
void T3dotmConfigureTrainerFonts(ImFontAtlas* atlas);
