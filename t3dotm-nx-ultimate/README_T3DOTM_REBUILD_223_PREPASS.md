# T3DOTM — v223 UE3 scene depth-prepass skip

Date: 2026-12-23

## Cross-project UE3 findings

The four UE3/Xbox 360 ports handle the same scene/model hazards differently:

| Project | Scene / model handling relevant to T3DOTM |
|---|---|
| **XMOW-nx** (`app/src/gow2_gpu.cpp`) | Defaults `gow2_sin_prepaso_z=true` and `gow2_sin_prepaso_enmascarado=true`. The 0.1.11 change skipped the depth-only prepass and the masked prepass; the ground/world came back. The comments say the prepass and the base pass have bitwise-different depth from separately compiled VS, so the base pass's GEQUAL rejects the world and it turns black. Real occlusion queries are left **off** (`gow2_oclusion_real=false`) because they hid the hero when depth was wrong. |
| **gears2-nx** (`gow2/src/gow2_gpu.cpp`) | Same `gow2_sin_prepaso_z=true` default; its scene is GREATER/GEQUAL, shadow maps LESS/LEQUAL. Real occlusion queries default on in gears2, but the prepass is skipped before the base pass. |
| **Gears-NX** (`app/src/me/masseffect/masseffect_native_draws.cpp`) | `masseffect_native_skip_prepass=true` skips EDRAM mode 5 scene prepass at screen width (not rectangle clears). The comment describes "black shards": the prepass depth disagrees with the material pass on slopes, and the material pass drops whole triangles. Occlusion queries are answered on the CPU (EVENT_WRITE_ZPD), not from a real GPU query. Skinned meshes use indexed vertex-fetch buffers (bone palettes) copied whole and read by the shader; the native renderer has explicit handling for those indexed buffers. |
| **Deadpool-nx** (`app/src/renut_engine/gpu/render/`) | Renut D3D renderer, not the native renderer. UE3-specific safety: `banjo_deko3d_native_16bit=false` to avoid black 16-bit texture corruption on Switch; `banjo_renut_stream_redeem=false` for UE3 vertex-stream safety; `banjo_renut_dynamic_texture_rows=false` and `blur_renut_texture_pool=false` for UE3 streaming/render-target reuse safety. It also has the `Deko3DVolumeAsArray` LUT workaround (Ryubing copy-engine workaround; not applicable to the real-console black layer). |

## v223 change

`nfsmw_dk_diag_skip_prepass` is enabled by default for this package. It skips:

- EDRAM mode 5 scene depth-only prepass at pitch 1040 (not rectangle-list clears);
- EDRAM mode 4 draws at pitch 1040 whose `RB_COLOR_MASK` is zero (the masked/alpha-tested prepass).

The base pass still writes its own depth; depth comparison, texture-sign/gamma
decoding, stencil and all other state are normal. The cvar is diagnostic until
the console result is known; do not leave it on in a final build without that
confirmation.

This is the first candidate from the four UE3 references rather than a random
T3DOTM cvar. XMOW and Gears-NX explicitly say the prepass can black out the
world/ground with GEQUAL; the T3DOTM v222 log does show the 1040-wide mode-5
prepass immediately before the 3C2 base pass.

## Output package

`out/package223_diag_skip_prepass/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,566,320 | `8D8E3294D6ACC203A206D52A6DC3974037BD4F0BB4B021D085DA03F707DB27B0` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 223.  Build successful; not device-tested here.
