# T3DOTM WFC layer rebuilt on renut_nx_ultimate_base

Date: 2026-12-22

## Baseline

- Upstream base: `ChanseyIsTheBest/renut_nx_ultimate_base`
- Base commit: `5c5e409a` (`Merge pull request #5 from masagrator/main`, 2026-12-21)
- The base checkout was fetched, reset to `origin/main` and cleaned before use.
- T3DOTM source layer: the current WFC project (`t3dotm-wfc`), not the old `t3dotm-nx` Renut attempt.

## What was migrated

The new port lives in `t3dotm-nx-ultimate/`:

- `wfc/switch/` — current WFC Switch application layer.
- `wfc/vulkan-t3dotm/` — current T3DOTM Vulkan renderer implementation (included as in the WFC tree).
- `wfc/tools/` — current WFC helper tools and shader pack files.
- `wfc/overrides.toml` — function-boundary list referenced by the WFC codegen manifest.
- `wfc/generated/` — regenerated with the **new base SDK's** `rexglue.exe`.
- `sdk/` — the new base SDK with the WFC Deko3D renderer pieces restored:
  - `src/x360/deko/`, `include/rex/x360/deko/`
  - `src/ui/deko3d/`, `include/rex/ui/deko3d/`
  - `thirdparty/SPIRV-Cross/`, `thirdparty/uam/`
  - deko3d switch options and `rexglue_switch_add_deko3d()` in `cmake/rexglue_switch.cmake`
  - the deko3d graphics backend selection in `CMakeLists.txt` and `src/system/CMakeLists.txt`

The base's own `app/` (Beautiful Katamari Renut game layer) is left in the tree as upstream
reference. This rebuild uses the WFC application layer and the WFC Deko3D renderer, not the
base's Renut app engine.

## Rebuild performed

1. Built the new base host generator with VS 2022 BuildTools + Clang:

   ```text
   sdk/out/win-amd64/rexglue.exe
   ```

2. Generated T3DOTM code with the new generator:

   ```text
   rexglue.exe codegen --ignore-stamp renut_manifest.toml
   ```

   Result: 629 files written, 0 unchanged, 0 deleted; 55.3 s.

3. Configured `wfc/switch/CMakeLists.txt` with:

   - the new base `sdk/`
   - `devkitA64-libnx49.cmake`
   - the private libnx 4.9 sysroot in `wfc/out/devkitpro-libnx49/libnx`
   - `T3DOTM_BUILD=212`
   - Deko3D Switch build (`T3DOTM_VULKAN_GRAPHICS=OFF`)

4. Built the `t3dotm` target. The NRO is `out/switch-wfc/t3dotm.nro`.

## Compatibility fixes required by the latest base SDK

- `main.cpp`: `rex::ui::nx::JuegoRecibeMando` -> `rex::ui::nx::GameReceivesGamepad`
  (renamed in the latest base SDK).
- `sdk/src/ui/switch_perf.cpp`: fixed the upstream missing `)` in the
  `R_SUCCEEDED(clkrstOpenSession(...))` condition.
- `wfc/switch/CMakeLists.txt`: removed the old `-Wl,--wrap=pthread_create`; the new
  base SDK no longer defines that wrapper.
- `wfc/switch/renut_base_compat.cpp`: provides the base Xenos plugin's required
  `rex::graphics::g_display_refresh_wait` and `banjo_vblank_from_display` cvar,
  which otherwise come from the base Renut app layer.
- `sdk/cmake/rexglue_switch.cmake`: kept the latest base's new startup wrappers and
  added only the old WFC deko3d helper/options; the deko3d build uses
  `switch_dk_libc.cpp` and omits the NVK-only Vulkan stub.

## Output package

`out/package212_wfc_on_renut_base/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,418,864 | `31D64B1461D545D902AA9FF45F337BF92655A9787DB2C3597116BE7654B59C26` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

The shader pack is the current WFC v196 pack, copied unchanged; the shader source/toolchain
was not changed by this migration.

## Status

- Host SDK generator: built successfully.
- New T3DOTM code generation: completed successfully.
- Switch NRO: built and packaged successfully.
- Device/emulator verification: **not performed in this rebuild**.
- The base's `tools/post_codegen.py` was not run on the WFC generated tree; it targets the
  base Renut game layer and its per-game lists, while this build uses the WFC application layer.
