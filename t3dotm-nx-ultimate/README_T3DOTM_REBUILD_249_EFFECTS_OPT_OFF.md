# T3DOTM — v249: effect-sensitive optimizations off (deadpool-nx/XMOW-nx comparison)

Date: 2026-12-23

## Findings from the project references

- The old WFC `package210_deko_all_depth_clear` NRO has the same shader
  binary (`48AC7E03...`), and its log also has `D45Ag5_* = 0/192`; its
  explosion effects being normal proves the 45A f5 zero/bloom theory was
  not the cause.
- deadpool-nx's Deko renderer has a game `RenderHooks` interface and a
  working GPU occlusion-query counter.  T3DOTM's new Deko only has the
  no-op `HooksPorDefecto()` (no T3DOTM `Clasificar`/`SpvDeVariante`
  implementation), and its occlusion-query methods are stubs
  (`TerminarOclusion` returns false = not measured; the system then uses
  its visible value).
- deadpool-nx also documents early-Z / only-alpha / invisible-draw skips
  as effect-sensitive (smoke, particles, glass, decals, lights).  XMOW-nx
  disables its Z/masked prepasses.

## v249 change (controlled test)

Turn off all of the effect-sensitive Deko optimizations while keeping the
v248 prepass selection and the confirmed fixes:

- `nfsmw_nativo_z_temprana=false`
- `nfsmw_nativo_saltar_invisibles=false`
- `nfsmw_nativo_ps_solo_alfa=false`
- `nfsmw_nativo_sin_ps_sin_color=false`
- `nfsmw_nativo_sin_desenfoque=false`

The pitch1040 prepass skip (aircraft exterior) and the 45A white-clear /
0.125-scale fixes stay as in v248.

This is a comparison build, not a claimed fix: if lights/explosion effects
come back, one of those optimization paths is the culprit; if they do not,
the missing effects are outside these optimizations (occlusion hooks /
effect variants are the next target).

## Output package

`out/package249_effects_opt_off/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,586,800 | `7224DBF22373CFCDDAB66E6A21544A56841524A575DF415537DCE2865636D648` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 249.  Build successful; not device-tested here.
