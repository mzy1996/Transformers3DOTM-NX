// t3dotm-nx: who throws? The engine starts doing work once the D3D pump's clock advances, and the first thing it does
// dies inside the C++ runtime's exception bookkeeping (rex_crash.log: pc = lr = image+0x53563cc, which lands at
// std::uncaught_exception()+0xC). That is the same class of failure the very first builds hit, so what matters now is
// not the crash but WHAT was thrown and FROM WHERE.
//
// --wrap=__cxa_throw turns every throw into a call to __wrap___cxa_throw with the original reachable as
// __real___cxa_throw, so the throw site (the return address kept in x30/lr at entry) and the exception's type_info
// name can be logged before the runtime takes over.
//
// Diagnostic build only (CMake T3DOTM_THROW_PROBE).

#if T3DOTM_THROW_PROBE

#include <cstdio>
#include <malloc.h>
#include <pthread.h>
#include <cxxabi.h>
#include <typeinfo>
#if defined(__SWITCH__)
#include <switch.h>
#endif

extern "C" void __real___cxa_throw(void* thrown_exception, struct std::type_info* tinfo,
                                   void (*dest)(void*)) __attribute__((noreturn));

extern "C" void __wrap___cxa_throw(void* thrown_exception, struct std::type_info* tinfo, void (*dest)(void*)) {
  static unsigned count = 0;
  if (++count <= 8) {
    // __builtin_return_address(0) is inside __cxa_throw's caller, i.e. the code that threw.
    void* site = __builtin_return_address(0);
    int status = -1;
    const char* name = tinfo ? tinfo->name() : "?";
    char* demangled = tinfo ? abi::__cxa_demangle(name, nullptr, nullptr, &status) : nullptr;
    fprintf(stderr, "[throw] n=%u ex=%p type=%s site=%p\n", count, thrown_exception,
            demangled ? demangled : name, site);
    if (demangled) {
      // abi::__cxa_demangle allocates with malloc; the runtime is about to unwind and this build has no free list of
      // its own, so it is deliberately not freed (a handful of small leaks in a diagnostic build).
      (void)0;
    }
  }
  __real___cxa_throw(thrown_exception, tinfo, dest);
}


// v60: el fallo real es `std::uncaught_exception()` entrando en `__cxa_get_globals()` con TLS invalido. Antes de
// arreglar el TLS hay que saber QUIEN la llama: --wrap de su simbolo mangled deja el llamante en x30 al entrar.
// v61: `std::uncaught_exception()` es inline en libstdc++, asi que su --wrap no enlaza nada (v60). Lo que si es un
// simbolo real es `__cxa_get_globals`, la llamada que devuelve el puntero malo. Se envuelve esa: deja el llamante en x30.
extern "C" void* __real___cxa_get_globals(void);

// v62: el llamante que falla hace `bl __cxa_get_globals ; ldr w0,[x0,#8]`, o sea que el puntero devuelto es malo en
// ESE hilo (TLS de C++ sin inicializar). Aqui se comprueba: si no parece una direccion valida, se devuelve un bloque
// propio a ceros. El unico uso observado es leer el contador de "excepciones sin capturar" (0 = no hay ninguna), asi que
// un bloque a cero es exactamente lo que ese codigo espera.
static char g_eh_globals_fallback[64] = {0};

extern "C" void* __wrap___cxa_get_globals(void) {
  static unsigned n = 0;
  void* real = __real___cxa_get_globals();
  const auto addr = reinterpret_cast<uintptr_t>(real);
  bool plausible = addr >= 0x1000u && addr < 0x0001000000000000ull && (addr % 8u) == 0u;
  int repaired_key = -1;
  if (!plausible) {
    /*
     * v33: libnx leaves the 27 user pthread key slots of pthread-created threads uninitialised
     * (threadTlsGet/Set read them at armGetTls()+0x108). If the real call returned that stale
     * garbage, find the one key whose slot holds this value and put a valid 16-byte libstdc++
     * __cxa_eh_globals block there. Then later calls, and eh_globals_dtor at threadExit, see a
     * freeable pointer instead of the garbage.
     */
    int matches = 0;
    int key = -1;
    for (int k = 0; k < 27; ++k) {
      if (pthread_getspecific(static_cast<pthread_key_t>(k)) == real) {
        ++matches;
        if (key < 0) key = k;
      }
    }
    if (matches == 1) {
      void* fresh = calloc(1, 16);
      if (fresh && pthread_setspecific(static_cast<pthread_key_t>(key), fresh) == 0) {
        void* readback = pthread_getspecific(static_cast<pthread_key_t>(key));
        real = fresh;
        plausible = true;
        repaired_key = key;
        if (readback != fresh) {
          std::fprintf(stderr, "[ehglobals] hilo=%u readback MISMATCH %p != %p\n",
                       static_cast<unsigned>(threadGetCurHandle()), readback, fresh);
        }
      } else if (fresh) {
        free(fresh);
      }
    }
  }
  if (++n <= 12) {
    fprintf(stderr, "[ehglobals] n=%u hilo=%u llamante=%p real=%p %s key=%d\n", n,
            static_cast<unsigned>(threadGetCurHandle()), __builtin_return_address(0), real,
            plausible ? (repaired_key >= 0 ? "FIXED slot" : "ok") : "MALO -> fallback",
            repaired_key);
  }
  return plausible ? real : static_cast<void*>(g_eh_globals_fallback);
}

#endif  // T3DOTM_THROW_PROBE


// t3dotm-wfc: quien pide memoria y cuanto. El arranque muere con std::bad_alloc en operator new
// (_Znwm+0x68) antes de cargar el modulo; con esto se ve el tamano exacto que falla.
extern "C" void* __real__Znwm(size_t n);
extern "C" void t3dotm_log_free_memory(void);

extern "C" void* __wrap__Znwm(size_t n) {
  try {
    return __real__Znwm(n);
  } catch (...) {
    fprintf(stderr, "[new] FALLO al reservar %zu bytes (%.1f MB)\n", n, double(n) / (1024.0 * 1024.0));
    t3dotm_log_free_memory();
    {
      struct mallinfo mi = mallinfo();
      fprintf(stderr, "[new]   heap: arena=%d fordblks=%d ordblks=%d\n", mi.arena, mi.fordblks, mi.ordblks);
    }
    // Quien pide: tres marcos hacia arriba (el 0 es este envoltorio).
    fprintf(stderr, "[new]   desde %p <- %p <- %p\n", __builtin_return_address(0), __builtin_return_address(1),
            __builtin_return_address(2));
    throw;
  }
}

extern "C" void* __real__Znam(size_t n);
extern "C" void* __wrap__Znam(size_t n) {
  try {
    return __real__Znam(n);
  } catch (...) {
    fprintf(stderr, "[new] FALLO (array) al reservar %zu bytes (%.1f MB)\n", n, double(n) / (1024.0 * 1024.0));
    throw;
  }
}

#if defined(__SWITCH__)
#include <switch.h>
#endif

// t3dotm-wfc: memoria libre en el momento del fallo, para saber si el problema es el modo de arranque
// (applet, ~400 MB) o una reserva concreta demasiado grande.
extern "C" void t3dotm_log_free_memory(void) {
#if defined(__SWITCH__)
  // InfoType 6 = memoria total del proceso; 7 = memoria usada. La diferencia es la libre.
  u64 total = 0, usada = 0;
  if (R_SUCCEEDED(svcGetInfo(&total, (InfoType)6, CUR_PROCESS_HANDLE, 0))) {
    svcGetInfo(&usada, (InfoType)7, CUR_PROCESS_HANDLE, 0);
    fprintf(stderr, "[mem] total=%.1f MB usada=%.1f MB libre=%.1f MB\n", double(total) / 1048576.0,
            double(usada) / 1048576.0, double(total - usada) / 1048576.0);
  }
#endif
}
