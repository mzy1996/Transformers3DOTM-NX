# T3DOTM — v244: restore the 45A f5 bloom bright-pass

Date: 2026-12-23

## Comparison at the same frame (f3000)

The user's Switch screenshot shows the car headlights lit but without the
large blue-white lens flare / bloom halo visible in the Xenia reference.
The v243 log explains it:

```text
D45Ag5_320: 0/192 sampled pixels with nonzero RGB
D45Ag5_560: 0/192
D45Ag5_160: 0/192
D45Ag0_560: 64/192
```

The whole 45A f5 bloom mip chain was zero.  This was already zero in v232
(before the v234 45A white clear), so it is not caused by the black-layer
fix.

## Root cause

The v231 prepass skip was too broad:

```cpp
if (modo_edram == 5 && (pitch_prepass == 560 || pitch_prepass == 280))
  return true;
```

It was meant for the depth-only 3D5 prepass, but the 45A f5 bloom
bright-pass also uses pitch 560 and mode 5 while having color mask `000F`.
The rule skipped that color pass; the 320/160 mip passes then sampled zero,
so lens flare, explosion glow and bloom disappeared.

## v244 change

Only skip mode-5 pitch 560/280 when the color mask is zero:

```cpp
if (modo_edram == 5 && (pitch_prepass == 560 || pitch_prepass == 280) &&
    (RB_COLOR_MASK & 0xFFFF) == 0)
  return true;
```

The depth-only prepass is still skipped; the 45A f5 bloom bright-pass now
runs.

Also set `nfsmw_nativo_r8_cada_fotograma=false` again: v243's R8 per-frame
recheck did not fix the menu and is not needed.

## Remaining

- Menu extra highlight: still unresolved.  v243 showed R8 per-frame recheck
  does not change it.
- v242's 2D0-only PS 52929 skip, 45A white-clear black fix, and 0.125-scale
  missing-1E1g3 injection fix remain.

## Output package

`out/package244_bloom_brightpass_restore/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,586,800 | `7DD52EAEF9EDDA33A165B08E3F280812966732B5C06F72BC1310CE92F6B509F4` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 244.  Build successful; not device-tested here.
