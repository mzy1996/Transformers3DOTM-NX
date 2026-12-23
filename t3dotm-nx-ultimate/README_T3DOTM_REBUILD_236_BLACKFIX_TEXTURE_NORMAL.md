# T3DOTM — v236: black layer fixed by 45A white clear; texture decode restored

Date: 2026-12-23

## v235 result

The black layer disappeared on real hardware.  The logs confirm the mechanism:

```text
R45Aprelight: 192/192 sampled pixels with nonzero RGB
R18F4S0: 192/192 sampled pixels with nonzero RGB
```

The v234 white clear at the actual PS 6D58 draw submission makes 45A's
min-blended deferred-lighting buffer nonblack; the VS DCB1 material group
then lights the world normally.  This is the first build where the black
layer is gone.

The overexposure remains.  `nfsmw_dk_diag_no_texture_sign=true` did not fix
it; it made the whole scene whiter (v235 screenshots show trees/rocks all
washed out).  The user also clarified the direction:

> overexposure happens while turning the view right between 90° and 180°.

That points to a view/sun-dependent exposure or lighting path, not a global
texture decode issue.

## v236 change

- Keep the verified 45A white-clear black-layer fix (`nfsmw_dk_diag_45a_clear_white=true`).
- Restore `nfsmw_dk_diag_no_texture_sign=false` (normal TextureSign/gamma decoding).
- Keep the v231 3D5 prepass skip and diagnostic probes/logs.

This isolates the remaining overexposure with the black layer fixed.

## Test

Test v236 with the same save/scene, turning right through 90°-180°:

- Is the black layer still gone?
- Does the cliff/sky overexposure still appear only in that right-turn range?
- Does the HUD remain visible?

## Output package

`out/package236_blackfix_texture_normal/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,578,608 | `F93AFC312F45271FEC2D79F6E9A66054376A2B4F50AFDAF465BD00D7610987E2` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 236.  Build successful; not device-tested here.
