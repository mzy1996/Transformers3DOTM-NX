# T3DOTM WFC layer rebuilt on renut_nx_ultimate_base — build 215

Date: 2026-12-22

## Full WFC thread migration

All thread-related changes from the old WFC SDK were migrated into the new base SDK.

Already in build 214:

- `sdk/src/system/xmemory.cpp` — `BaseHeap::Alloc` 64 KB heap stack-margin fix and
  opposite-direction retry.
- `sdk/src/system/xthread.cpp` — `XThread::AllocateStack` top-down.
- `sdk/src/kernel/xboxkrnl/xboxkrnl_memory.cpp` — `MmCreateKernelStack_entry` top-down.
- `sdk/src/kernel/crt/threading.cpp` — `CreateFiber_entry` top-down.

Added in build 215:

- `sdk/src/core/threading_posix.cpp` — the WFC TLS sanitization for Switch thread exit:
  - clear invalid pthread key slots at `Thread::Exit`, `Terminate`, and
    `ThreadStartRoutine` exit;
  - call libnx `threadExit()` directly after the final sanitize;
  - sanitize both `tpidrro_el0+0x108` and libnx's `thread->tls_array` if they differ.
- `sdk/src/ui/switch_perf.cpp` — the WFC thread entry/exit wrappers:
  - `__wrap_threadCreate` now runs the real entry through
    `ThreadEntryClearTlsSlots` (clears the 27 TLS key slots before the guest entry);
  - `__wrap_pthread_create` routes pthread start routines through
    `PthreadStartSanitize`, which sanitizes the slots before returning;
  - `__wrap_threadCreate` preserves the new base's thread registration and
    `RexSwitchAppThreadCreated` hooks.
- `wfc/switch/CMakeLists.txt` — restored `-Wl,--wrap=pthread_create`.

This is the complete set of thread-related files the old WFC SDK changed relative
to its upstream base.

## Output package

`out/package215_wfc_on_renut_base/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,418,864 | `3DB0027D9D31AE6F8A85C30B7C12CE295BD1E02BB65B6AE45D7225DDFB7BE95B` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 215.

## Status

- v215 build: successful.
- Device/emulator test after this migration: not performed here.
