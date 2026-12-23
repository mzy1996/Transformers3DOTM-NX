# T3DOTM — v250: occlusion queries return visible (1000 samples)

Date: 2026-12-23

## v249 result

Turning off early-Z, invisible-draw skip, only-alpha/no-color PS and
no-radial-blur did not restore lights/explosion effects.  Those optimization
paths are ruled out.

## v250

The deadpool-nx/XMOW-nx comparison pointed at the game's occlusion queries.
T3DOTM Deko's `RenderDk::TerminarOclusion` was a stub:

```cpp
muestras = 0;
return false;  // not measured; system uses its "visible" value
```

The actual meaning of that fallback was never verified.  v250 makes the
query explicitly visible:

```cpp
muestras = 1000;  // same sample count as the old WFC emulation
return true;
```

This should make the game's visibility test for lights/explosion effects
consider them visible.  The v249 optimization-off switches remain off in
this build; the pitch1040 prepass rule from v248 and the 45A white-clear /
0.125-scale fixes remain.

This is still an experimental build, not a verified fix.

## Output package

`out/package250_occlusion_visible/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,586,800 | `F6BA89033D0D5FD95EF9B40DD85AA2ACFE561A2CDBC860369DA7E2C585E94882` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 250.  Build successful; not device-tested here.
