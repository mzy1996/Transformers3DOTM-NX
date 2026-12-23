#pragma once
// Trainer.xex (TU1, 415608A4 / 262F2D45) portado a t3dotm-wfc.
//
// Estado compartido de las opciones del trainer. Lo leen las funciones
// recompiladas (hilos del juego) y lo escribe el menu ImGui (hilo de UI).
// Del trainer original (flags en 0x910466A8) quedan:
//   +4 God Mode, +12 No Reload, +16 Inf Nands.
// Instant Kill (+8) se retiro del menu del port.

enum T3dotmTrainerCheat : int {
  kT3dotmTrainerGodMode = 0,
  kT3dotmTrainerNoReload = 1,
  kT3dotmTrainerInfNands = 2,
  kT3dotmTrainerCheatCount = 3,
};

// Sin bloqueos: activo se consulta en cada golpe/escritura de los hilos del
// juego; Cambiar solo se llama desde el menu (hilo de UI). Un indice fuera de
// rango se considera desactivado / se ignora.
extern "C" bool T3dotmTrainerCheatActivo(int indice);
extern "C" void T3dotmTrainerCheatCambiar(int indice, bool activo);
