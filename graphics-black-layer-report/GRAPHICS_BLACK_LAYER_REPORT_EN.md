# Graphics Investigation Report

## Transformers: Dark of the Moon (Switch): persistent black/missing rendering layer in Deko3D, compared with the Vulkan renderer renderer

Date: 2026-12-22  
Scope: graphics only. Startup and repository/build-version history are intentionally omitted.

---

## 1. Executive summary

The Deko3D build now reaches actual gameplay and has a working final presentation path, but its **scene rendering still contains large black areas**:

- In the opening real-time cutscene (outside the aircraft), a whole background region is not rendered.
- During gameplay, the environment is often covered by a dark/black layer.
- After player control begins, many models/triangles become black. The character and HUD remain visible, so the problem is upstream of the HUD/presenter.

The Vulkan renderer renderer is complementary:

- **Vulkan renderer has no black layer** and shows the full scene geometry.
- **Deko3D has the correct model occlusion/layering** but has the black layer.
- Vulkan's full-scene visibility was obtained with a depth-`ALWAYS` fallback (v181), which breaks model layering. Porting that directly would lose Deko3D's one correct property.

The goal is therefore: **transfer the part of Vulkan that restores full scene visibility into Deko3D while keeping Deko3D's real guest depth comparison and correct occlusion.**

The latest Deko3D experiment (v210) generalized the per-frame depth reset from the Vulkan v177/v178 investigation to every `base 000` scene depth target in Deko. The log confirms that four base-000 scene depth targets are now cleared every frame, but the user reports **no visual change**. Stale-depth clearing alone is therefore **not sufficient** and is not the complete root cause.

---

## 2. Concrete visual symptoms

From the user's device tests and the saved probe frames:

1. **Opening airplane-exterior real-time cutscene**
   - A large background region is not rendered at all (visible black area).
2. **After player control**
   - Large parts of the terrain/environment are black.
   - Many models or individual large triangles are black/missing.
   - HUD and the robot character remain visible; the robot is generally darker than the Vulkan reference.
3. **Vulkan comparison**
   - No black layer; terrain/sky geometry is visible.
   - Model occlusion/layer order is wrong and the scene composition is still incorrect, so Vulkan is not a correct final implementation either.

Evidence images (all in this report folder):

| File | What it shows |
|---|---|
| `evidence/images/deko_v208_final_f2280.png` | Deko3D v208 gameplay: character and HUD visible, environment largely black. |
| `evidence/images/deko_v210_final_f2880.png` | Deko3D v210 later gameplay: bright terrain and character are visible, but large black triangular holes/models remain. |
| `evidence/images/vulkan_reference_closeup.jpg` | User-supplied Vulkan renderer close-up: full bright scene, no black layer. |
| `evidence/images/vulkan_reference_gameplay.jpg` | User-supplied Vulkan renderer gameplay: full sky/terrain visible, but this renderer has wrong model layering. |

The two user-supplied JPGs were explicitly confirmed to be **Vulkan renderer output, not Deko3D output and not a "known-good Deko3D" reference**.

---

## 3. What the Deko3D logs prove

### 3.1 The presenter/final output is working

Deko3D logs contain a readback of the final resolved guest image:

```text
T3DOTM probe final-source: swapbase 1F5F8000 exact=true desde_destino=false origen=1280x720 fmt=28
T3DOTM frame 2880 final: 192/192 sampled pixels with nonzero RGB
```

- The final source is a 1280x720 RGBA8 texture.
- The swap has been presented (`first GPU swap ... presented=true`, `deko3d presented a guest front buffer`).
- The saved `FINALfull` probe is the actual final source, and it contains the character/HUD as well as some terrain.
- Therefore, the black layer is not simply "the presenter never received a frame" or "the final image is entirely zero".

### 3.2 The black areas are already present in the scene target

The raw HDR scene target (`3C2`, guest format 3, pitch 1040) and its intermediates show the same black regions before final composition.

v210 statistics from the saved PPM probes (downscaled RGB probes):

| Frame | Target | Average RGB | Pixels with max(R,G,B) <= 8 |
|---|---|---|---|
| 2880 | `FINALfull` | (64.0, 57.4, 49.6) | 55.1% |
| 2880 | `3C2full` | (38.1, 35.4, 26.2) | 76.0% |
| 2880 | `D3D5g2full` | (35.8, 31.9, 27.3) | 75.8% |
| 2520 | `FINALfull` | (57.8, 51.9, 44.6) | 60.2% |
| 2040 | `FINALfull` | (16.9, 15.7, 15.5) | 66.9% |

The important point is that the raw scene/HDR targets are already dark and contain the black holes; this is not a post-process/presenter-only problem.

### 3.3 No obvious shader/upload rejection is logged

For the tested run:

- 251 shaders loaded from the pack.
- No "unsupported texture format" warning was emitted.
- Deko reports zero rejected draws (`0 rechazados en total`).
- Several hundred textures were alive and being uploaded (up to 523 live textures in the final 10-second report).
- No device-lost/MMU error was recorded.

This does not prove texture decoding is correct; it only means there is no explicit fallback/rejection message from the Deko3D texture path.

### 3.4 The v194-v196 texture-sign shader path is active in the problem frames

Deko `dibujos.cpp` packs per-sampler Xenos `TextureSign` values into shared words 124/125 and sets specialization bit `0x400` (`kSpecGammaTex`). The v194-v196 shader pack contains this decode path.

Example from the v210 log at the black-triangle gameplay frame:

```text
frame 2880 3C2 gamma masks: w124 00077770 w125 00000000 spec 00008600
```

Other gameplay frames show `w124 00777770` / `00077770`. This confirms that the texture-sign/gamma decode path is active in the affected scene. It is a plausible area for an expert to verify, but it is not yet proven to be the cause of the black holes.

### 3.5 Deko's real depth path is correct by design; v210 did not fix the symptom

Deko `dibujos.cpp` maps the guest depth compare directly into deko3d's enum:

```cpp
// deko3d DkCompareOp starts at 1: Never=1 ... GEqual=7 ... Always=8
ds.depthCompareOp = DkCompareOp(((d >> 4) & 0x7) + 1);
```

The log records the expected guest state for the main HDR scene draws, e.g. `depth 00700766` (depth test on, depth write on, compare GEQUAL), with reversed viewport Z (`1.0..0.0`).

`destinos.cpp` previously cleared only the `(base 000, format 1, pitch 1040)` depth target at end of frame. However the game creates and uses several base-000 scene depth targets:

```text
base 000, format 1, pitch 1040
base 000, format 1, pitch 1280
base 000, format 1, pitch 520
base 000, format 1, pitch 640
```

v210 changed the end-of-frame clear to reset every base-000 scene depth target. The v210 log confirms the new loop ran:

```text
frame 2400 end-frame depth-clear: 4 base-000 scene depth targets, z 0.0
frame 2520 end-frame depth-clear: 4 base-000 scene depth targets, z 0.0
frame 2880 end-frame depth-clear: 4 base-000 scene depth targets, z 0.0
```

But the user's on-device check says there was **no visual change**, and the v210 `FINALfull_f2880` probe still shows the large black triangular holes. Therefore:

- The "only 1040 was cleared" bug is real and is now fixed in code.
- But it is **not the cause of the remaining black layer**.

---

## 4. Vulkan renderer comparison (graphics-only history)

The Vulkan renderer implementation contains important negative and positive evidence:

- A missing real 3D LUT texture (`Texture3D` sampler S1, 32x32) caused a major black-screen component (v173 investigation).
- With real guest depth comparison, several passes still produced black geometry.
- v176: forcing real guest depth without per-frame depth reset reintroduced black geometry.
- v177: per-frame depth reset was added; v178: same-layout depth barriers were added; the picture returned, but scene visibility/gameplay still had failures.
- v181: **global depth `ALWAYS`** produced "all scenes visible / no MMU" but the user confirmed the **model occlusion/layer order was wrong** compared with the target.
- v182 hybrid/owner attempts and v188/v190/v192 depth-owner or Z-write-suppression experiments did not produce correct full-scene gameplay.

Thus Vulkan's "no black layer" path is currently tied to losing correct depth ordering (`ALWAYS`). A naive port of that behavior to Deko3D is not acceptable: it would remove the one property Deko currently gets right.

---

## 5. Open hypotheses / suggested next investigations

These are the specific questions an expert should focus on.

### H1. Real-depth values are wrong for some T3DOTM passes (highest priority)

Evidence for:

- Deko's real GEQUAL path shows correct occlusion for the triangles that do draw.
- Vulkan with `ALWAYS` shows the missing geometry; Vulkan with real depth does not.
- Clearing all base-000 target depths (v210) did not fix it.

Things to verify in Deko3D:

- Mapping of guest depth formats `D24S8` and `D24FS8` to host `DkImageFormat_Z24S8`. Deko currently uses D24S8 for both guest depth formats.
- Viewport Z mapping (`zscale/zoffset`, reversed Z 1..0) for all draw types, not only the main 1040 target.
- Depth clear value and stencil value, depth resolve/copy paths, and whether a depth prepass writes values different from the following color pass.
- Whether the black holes align with a specific depth-writing pass/camera/primitive type.
- Diagnostic proposal: force Deko depth compare to `ALWAYS` in a throwaway build only, to confirm that the holes disappear. Do **not** ship that as the fix because it will reproduce Vulkan's layering failures.

### H2. Texture-sign / gamma decode path

Evidence for:

- Affected gameplay frames activate `w124 = 0x00077770` / `0x00777770`, `spec = 0x8600` (gamma decode path).
- v194-v196 added/rewrote 138 pixel shaders for unsigned-biased, gamma, and signed texture fetch behavior; those changes had never been visually validated because earlier builds failed before gameplay.
- v97 Deko itself also has the black layer, so the issue pre-dates v194-v196, but the v196 rewrite may still be wrong or incomplete.

Things to verify:

- `kUnsignedBiased`: should be `2*u - 1` (Xenos TextureSign definition in `rex/graphics/xenos.h`).
- `kGamma`: "linearized when sampled" — verify the exact transfer function and precision used by the Vulkan renderer shader path versus Deko's appended UBO masks.
- `kSigned`: SNORM paired view path, per-output-channel swizzle mapping, and signed/unsigned fallback behavior.
- Whether the black triangles use one of these signs; compare the same draw's normalized fetch constants in Vulkan renderer and Deko logs.
- Compare the texture-sign decode helper used by the translated HLSL shaders directly between `t3dotm-wfc/vulkan-t3dotm` and Deko.

### H3. NFSMW-specific deferred-sky guard

Deko's deferred-sky optimization is NFSMW-specific:

```cpp
constexpr uint64_t kHuellaCielo = 0x28AA3CDAC6C19705ull;
constexpr uint32_t kIndicesDomoCielo = 480;
```

The v208/v210 logs repeatedly say:

```text
0.00 cielos aplazados (guardia mirando)
```

The guard never advances for T3DOTM. The NFSMW sky fingerprint/index count does not match Transformers. That means the "defer sky until after opaques" behavior is not running for this game. It may or may not be related to the missing background, but the heuristic is clearly not adapted to T3DOTM and should be reviewed for the sky/background problem.

### H4. Other NFSMW-derived renderer assumptions

The Deko renderer is derived from the NFSMW port and still uses NFSMW-named CVars/heuristics and fingerprints. An expert should audit assumptions that are tied to NFSMW:

- shadow-minimum paired fetch (`nfsmw_nativo_sombra_minimo`-style paths);
- early-Z variant code;
- sky fingerprint/index count;
- composite/bright-pass fingerprints;
- any render-target or depth ownership assumptions inherited from the NFSMW path.

This is secondary unless the above depth/texture checks are ruled out.

---

## 6. Suggested diagnostic matrix

| Experiment | Expected diagnosis |
|---|---|
| Deko with depth compare forced to `ALWAYS` (diagnostic only) | If black holes/background disappear: depth rejection. If not: texture/shader/geometry path. |
| Same, but only for `3C2` scene draws (not all passes) | Narrows whether depth is wrong in the scene pass or in an upstream prepass. |
| Compare Vulkan renderer and Deko draw state for the same frame/primitive using gamma masks `0x77770` | Finds whether the difference is depth, texture-sign decode, or state translation. |
| Replace the v196 shader pack with the v97 pack | Known v97 has the black layer too, so this should be treated as a negative control, not a fix. |
| Disable/generalize the T3DOTM sky guard | Tests whether the specific sky/background ordering is contributing to missing background. |

---

## 7. Relevant source files and artifacts

### Deko3D renderer (current modified copy)

The actual current Deko source files are included here (the source checkout itself is a nested SDK Git repository, so these copies are the tracked review copy):

- `graphics-black-layer-report/source/deko/dibujos.cpp`
  - per-draw state, texture-sign masks, depth state, shadow/sky heuristics.
  - key lines: 1794-1860 (texture sign), 1949-1983 (deferred sky), 2070-2110 (depth state).
- `graphics-black-layer-report/source/deko/destinos.cpp`
  - render targets, resolves, output, frame end/depth clears.
  - key lines: 2422-2446 (v210 all base-000 depth-target clear).
- `graphics-black-layer-report/source/deko/texturas.cpp`
  - texture format mapping, volume/signed view handling, texture upload.
- `graphics-black-layer-report/source/deko/geometria.cpp`
  - geometry buffers.

The same files originate from `repos/rexglue-sdk/src/x360/deko/` in the working checkout.

A diff against the current upstream rexglue-sdk checkout is included at:

```text
patches/rexglue-sdk-deko-current.patch
```

The current Deko source is an overlay on top of `rexglue/rexglue-sdk` commit `f961303` (`x360: present the most-recent resolved frame ...`).

### Vulkan renderer implementation (included for comparison)

- `t3dotm-wfc/vulkan-t3dotm/*.cpp` / `*.h` — Vulkan renderer, command processor, targets, descriptor layout, copies, present.
- `t3dotm-wfc/vulkan-rewrite/IMPLEMENTATION_STATUS.md` — detailed history of the Vulkan depth/visibility experiments (v173-v181 and later).
- `t3dotm-wfc/switch/main.cpp`, `graphics.cpp`, `CMakeLists.txt` — app shell and build configuration.

### Evidence

- `evidence/logs/v208_deko_t3dotm_001.log`
- `evidence/logs/v210_deko_t3dotm_001.log`
- `evidence/images/*` — Deko probes and Vulkan reference images (see section 2).

### Build artifacts and hashes (graphics comparison)

| Item | SHA-256 |
|---|---|
| Deko v208 NRO | `5A0C5311020FAABD7D64DAD90D44210F90F655C82C8F6A553D95FD3BB40DDF7D` |
| Deko v210 NRO | `C84B5CF34DECAE61107A61C7F0C177026176D915584B5346DEF0CD2DE7A4795C` |
| Deko shader pack used by v208/v210 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |

v210 differs from v208 only in the Deko depth-target clear loop. The device result was "no change", which is the key negative evidence.

---

## 8. One-sentence ask

**What is the smallest way to make Deko3D match Vulkan renderer's full-scene visibility without using Vulkan's depth-`ALWAYS` behavior, while retaining Deko3D's correct guest-depth occlusion?**
