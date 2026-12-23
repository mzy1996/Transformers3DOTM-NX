# T3DOTM — v251: restore the v248 baseline after v249/v250 experiments

Date: 2026-12-23

## v250 result (user)

- black layer starts at the gate (image 2) and persists;
- the character's ground shadow disappeared in image 1;
- car lights / lens flare still not restored;
- weapon explosion/hit effects still not restored;
- the aircraft exterior and its previous black-layer state remained OK.

Forcing occlusion queries to return visible (1000 samples) did not fix the
effects; it made the game's shadow/visibility logic wrong.  v249's five
optimization-off switches did not restore effects either.

## v251

Restore the v248 behavior:

- `nfsmw_nativo_z_temprana=true`
- `nfsmw_nativo_saltar_invisibles=true`
- `nfsmw_nativo_ps_solo_alfa=true`
- `nfsmw_nativo_sin_ps_sin_color=true`
- `nfsmw_nativo_sin_desenfoque=true`
- occlusion query stub returns false/0 again;
- keep v248's pitch1040 prepass skip only (aircraft exterior);
- keep 45A white-clear black fix and 0.125-scale missing-1E1g3 fix;
- keep R8 per-frame recheck, PS52929 skip and menu depth clear off.

This is a rollback baseline, not a fix for the missing light/explosion
effects.  The effect cause is still open.

## Output package

`out/package251_restore_v248_baseline/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,586,800 | `56EDCE39856AB1D2A21C18A12C0DD08928F4957E472C812FBBD10E3134C0EC48` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 251.  Build successful; not device-tested here.
