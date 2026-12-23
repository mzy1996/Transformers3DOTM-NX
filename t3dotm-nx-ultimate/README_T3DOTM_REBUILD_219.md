# T3DOTM WFC layer rebuilt on renut_nx_ultimate_base — build 219

Date: 2026-12-22

## v218 crash root cause

v218 reached the title screen and frame 360, then crashed in the guest copy at
`0x10401880` (`sub_827804A0`, caller `sub_82774C78`, loop `sub_830E8F10`).
The cause was not the lazy memory commit.  The new base recompiler generated
`sub_830E8E48` with an intra-function branch turned into a call:

```cpp
if (!ctx.cr6.eq) {
    sub_830E8EC8(ctx, base);
    return;
}
```

That returns without restoring r25-r31.  The `+252` on r29 escaped into
`sub_830E8F10`, so the FString loop jumped from i=1 to i=253 with a garbage
source pointer and length.  Old WFC had already patched this as v29.  v219
restores the local `goto loc_830E8EC8`.

## Other codegen fixes restored

The new base codegen had the same regressions old WFC had patched:

- **v45** `sub_832C5420`: the recompiler desynced and dropped allocator pool
  branches.  Restored the old WFC reconstruction; without it the function fell
  through and corrupted the global allocator vtable.
- **6 manually added functions**: `sub_8267DF38`, `sub_831F6C48`,
  `sub_82E85B20`, `sub_82635588`, `sub_82A79800`, `sub_831736D0`.
- **883 gap-sweep functions** from `t3dotm_recomp.extra.cpp` (v48), with
  declarations, address table entries, registrar calls and `sources.cmake`
  entries added.

After this, the new generated function set is the same as old WFC's:
111,931 functions (old missing in new: 0).

The new post-codegen scripts are:

- `wfc/tools/apply_t3dotm_codegen_fixes.py`
- `wfc/tools/apply_t3dotm_trainer.py`

Both must be run after any fresh codegen before building.

## Already in 218

- lazy virtual commit and first-touch backing;
- deferred zeroing (`IsCommitDeferred`);
- trainer injections, F8 dialog and `L+R+L3+R3` hotkey;
- top-down stacks, 64 KB heap margin, TLS/thread wrappers;
- dynamic thunk fallback in `function_dispatcher.cpp`.

## Output package

`out/package219_wfc_on_renut_base/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,558,128 | `5E2C4BD8B65CB10E82FAFCDC027361AB7D765FDF5F5226FC44ED5D40BEF07A89` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 219.

## Status

- v219 build: successful.
- Device/emulator test after this migration: not performed here.
