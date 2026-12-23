# T3DOTM WFC layer rebuilt on renut_nx_ultimate_base — build 218

Date: 2026-12-22

## v215 crash and v218 fix

v215 passed the old `0x37080000` allocation failure and reached the title screen,
but crashed on a first-touch read of guest page `0x10401880` (`sub_827804A0`,
inside the 880.5 MB virtual grant). The new base `RexGmCommit` still backed the
whole grant eagerly; old WFC deferred it until first touch.

v218 ports the old WFC memory fix into the new base memory system:

- `sdk/src/core/guest_memory_switch.cpp/.h`: lazy ranges, 4 MB first-touch
  backing, `CommitEager`, `RexGmLazyPending`, lazy removal on decommit;
- `sdk/src/core/memory_switch.cpp`: `IsCommitDeferred`;
- `sdk/include/rex/memory/utils.h`: declaration;
- `sdk/src/kernel/xboxkrnl/xboxkrnl_memory.cpp`: skip eager zeroing of a deferred
  range (backing is zeroed when the chunk is created).

## Trainer reimplementation

The fresh new-base codegen had lost all three trainer injections. They were
re-derived from the new generated code (`sub_827FD6C0` and `sub_82ECD4A0`, whose
instruction structure is identical to the old WFC version except for the missing
trainer blocks) and inserted with:

`wfc/tools/apply_t3dotm_trainer.py`

- `sub_827FD6C0`: No Reload skips the final `stw` at `0x827FD73C`;
- `sub_827FD6C0`: Inf Nands skips the `stw` at `0x827FD768`;
- `sub_82ECD4A0`: God Mode clamps health written at `0x82ECD4D4` to 100 when
  active, `r7 == 0`, and the float is in `[10.0, 100.0]`.

The script is idempotent and locates the functions by name in the new generated
files, not by old file index.

The Switch input driver now maps `L + R + L3 + R3` to `F8`, which opens the
trainer dialog already registered by `wfc/switch/main.cpp`. Without this hotkey
the trainer menu could not be opened.

## Other old WFC fixes migrated

- 64 KB heap margin and opposite-direction retry (`BaseHeap::Alloc`);
- top-down guest stacks (`XThread::AllocateStack`, `MmCreateKernelStack_entry`,
  `CreateFiber_entry`);
- TLS slot sanitization and `threadExit` handling (`threading_posix.cpp`);
- `threadCreate`/`pthread_create` TLS entry/exit wrappers (`switch_perf.cpp`) and
  `-Wl,--wrap=pthread_create`;
- dynamic linker thunk fallbacks in `function_dispatcher.cpp` (`ReturnThunk`,
  virtual/member/branch/adjust-this/bool-adapter thunks);
- trainer hotkey in `switch_input_driver.cpp`.

Old WFC items that the new base already has in a newer form were not overwritten:
TU/update-partition XEX patch loading, read-watch hot-read handling, and the
newer memory/window-block code. The old WFC guest-window cap and 768 MB heap
were not copied because the new base uses lazy virtual commits and its 1 GB heap
already reached the title screen in v215.

## Output package

`out/package218_wfc_on_renut_base/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,427,056 | `5645DEEFAA08AEE0BED85776806609E36F7B44CB3D5485036B3A3002FE3B755D` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 218.

## Status

- v218 build: successful.
- Device/emulator test after this migration: not performed here.
