# T3DOTM — v224 PS 55D770 black-material diagnostic

Date: 2026-12-23

## v223 result and the remaining layer

The user confirmed v223 fixed the main scene/ground black regions; only one
black layer remained.  v223 logs/probes show:

- `3C2@2` and `3C2@10` are `0/192`, then draw 125 raises it to `64/192`;
- at draw 275 the nonzero count drops to `50/192` and stays there;
- draw 275 is `VS DCB1FACD81238144 / PS 55D770DA1704CC4E` (5622 elements, 5
  textures, `cc 87000007` so fixed-function alpha test is off);
- the same PS group has a `clip(v252.z > r0.w)` in its HLSL and samples
  S0/S1/S2/S3/S4.  It overwrites already-coloured 3C2 pixels with black.

So the remaining black layer is a specific material group, not the prepass,
stencil, texture-sign, LUT or presenter.

## v224 diagnostic

`nfsmw_dk_diag_skip_ps55d770=true` skips only draws whose pixel shader hash is
`55D770DA1704CC4E`; the v223 prepass skip remains enabled.  On the first four
such draws it logs the five fetch constants (dimension and guest format) under
the tag `[v224] PS 55D770`.

This is a diagnostic, not a fix: skipping the material removes the foliage/
scene objects that use it.  The test answers whether the black patches vanish
(then the PS 55D770 material path is the target) or remain (then another group
is also involved).  The `[v224] PS 55D770` fetch lines will identify which
texture/dimension/format the material uses.

## Output package

`out/package224_diag_skip_ps55d770/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,570,416 | `D42792CA86A48CAA48FC56CB84476171293DD4F976D6A486C2B8BD23C41E1E67` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 224.  Build successful; not device-tested here.
