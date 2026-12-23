# T3DOTM — v233 experimental white clear of 45A

Date: 2026-12-23

## v232 results

The true 3D5 RectangleList prepass skip (v231/v232) did **not** remove the
black layer.  The new diagnostics are decisive:

```text
frame 2280 R45Aprelight: 0/192
frame 2400 R45Aprelight: 0/192
frame 2640 R45Aprelight: 0/192
frame 2760 R45Aprelight: 0/192
frame 2880 R45Aprelight: 0/192
frame 3000 R45Aprelight: 0/192
```

`R45Aprelight` is sampled after the A4A9 clear draw and before the first
PS `6D58...` lighting draw.  It is black.  The 45A f0 lighting blend is
`min(SrcColor, DstColor)` (op 2 = MIN), so a black initial value can never be
brightened by any light draw.  This explains why 45A lighting (and the
VS DCB1 material group sampling it) stays black.

The v230 sampler log also shows the PS 6D58 lighting draw reads:

```text
S0 base 18FF6000 520x296 fmt 23 (depth)
S1 base 1861B000 ... fmt 22
S2 base 1E66E000 ... fmt 6
```

so the lighting pass inputs are not simply the 3C2 color texture.

## v233 change

For diagnosis, `nfsmw_dk_diag_45a_clear_white=true` (default on in this build)
clears the currently bound 45A color target to white once per frame, immediately
before the first PS `6D58...` lighting draw, using:

```cpp
dkCmdBufClearColorFloat(nucleo_.comandos(), 0, DkColorMask_RGBA, 1, 1, 1, 1);
```

This overrides the black A4A9 clear result and lets the min-blended lighting
draws accumulate from white.  The v231 3D5 skip and v232 probes remain.

If the black layer disappears (or the scene lighting becomes correct), the
root cause is the 45A clear value; the final fix will replace this experimental
clear with the correct A4A9/clear behavior.  If the black layer remains, the
lighting draws themselves output black and the next target is the PS 6D58
inputs/UBO/shadow sampling.

The HUD is not skipped (no mode-4 skip).

## Output package

`out/package233_clear45a_white/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,578,608 | `6F2AB56A23B9DB71B393501C59B76FC49F135DF248B3133DB9C7AD2516122E68` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 233.  Build successful; not device-tested here.
