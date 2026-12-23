# T3DOTM — v231 true 3D5 prepass skip (RectangleList)

Date: 2026-12-23

## Correction: v225 did not skip the 3D5 prepass

v225 changed the pitch-1040 skip to `if (tipo_prepass != 8)` for all pitches.
The 3D5 depth prepasses are RectangleList draws (`type 8`), so they were
explicitly excluded and remained in the v225 log:

```text
frame 4920 pass-begin C0=000f0 D=3D5f1 pitch=560 mask=0000
```

Therefore v225's "skip 3D5" test was invalid; the black layer remaining did
not rule out the 3D5 depth/prepass path.

## v231 change

Add an explicit v231 skip before the existing v223 condition:

```cpp
if (modo_edram == 5 && (pitch_prepass == 560 || pitch_prepass == 280)) {
  return true;
}
```

This skips the depth-only 3D5 lighting-depth prepasses including their
RectangleList (type 8) draws, while:

- keeping the v223 pitch-1040 scene prepass skip;
- keeping HUD draws (HUD is not mode-5 depth-only);
- keeping v230's 45A PS 6D58 sampler-fetch logging;
- keeping v228/v229 S0 probes.

## Test

- If the black layer disappears: the 45A deferred-lighting pass was being
  rejected by the 3D5 depth test; next step narrow the fix to the exact 3D5
  depth target.
- If the black layer remains: use the v230 `[v230] 45A` sampler-fetch lines to
  inspect the lighting inputs; next target is the PS 6D58 lighting output.

The HUD must remain visible; this build does not skip mode-4 colour HUD draws.

## Output package

`out/package231_skip_3d5_rectlist/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,574,512 | `7BA2D55F1AE84312734B44140088E23CB58856D756082FFB33BAB73737DE0BB8` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 231.  Build successful; not device-tested here.
