# T3DOTM — v227 45A bloom-input probe

Date: 2026-12-23

## Why this probe

The remaining black layer is already in 3C2/1E1g3 in the back-view frames
(f5040), so it is before the tonemap/bloom output chain.  The direct black
writer is the VS `DCB1FACD81238144` material group (PS `AD97...`, `B550...`,
`55D770...`, `53E10...`).  PS `55D770` samples S0 at `18F40000`, a 520x296
RGBA8 resolve of EDRAM base `45A`.

Old WFC notes identify 45A f5 560/320/160 as the bloom mip chain (not a
lighting buffer; the earlier "lighting buffer" description in our notes was
wrong).  Old `D45Ag5` probes read 0/192, but 45A is guest format 5 and that
readback may be unreliable, so it does not prove the bloom input is black.

## v227 change

Adds a ninth full-frame probe `R18F4full`, reading the resolved texture at
`0x18F40000` (520x296 RGBA8) at the normal probe frames.  v226's rendering
behavior is unchanged: prepass skip is pitch-1040 only, HUD is restored, all
other diagnostics are off.

## How to read it

Compare `t3dotm-v85-R18F4full-fN.ppm` with `t3dotm-v85-3C2full-fN.ppm` at
the black-layer frames (for example f4800/f5040/f5280):

- `R18F4full` is black/zero where 3C2 is black: the 45A bloom input itself is
  black.  Next target is the 45A bloom mip-chain generation/clear.
- `R18F4full` has nonzero/bright content where 3C2 is black: the PS 55D770
  group is computing/outputting black despite a non-black bloom input; next
  target is its sampler/constants/output or the VS DCB1 inputs.

The probe is diagnostic only; it does not change the rendered image.

## Output package

`out/package227_probe_r18f4/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,570,416 | `62B7929F23740976F5CDF4CFE4B0F00F51924826D4C69D14651BCADF54CC696D` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 227.  Build successful; not device-tested here.
