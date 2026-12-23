# T3DOTM — v226 HUD regression fix (revert prepass range)

Date: 2026-12-23

## v225 regression

The user reported that v225 lost the HUD health and weapon/ammo bars; only
the empty slots remained.  v225 had extended the UE3 prepass skip from pitch
1040 to every pitch (mode 5 and mode 4 with colour mask zero).  That change
also removed non-1040 HUD strip/prepass work, while it did **not** remove the
remaining black layer.

The v225 log also confirms that the historical 180-degree overexposure fix is
still present and was triggered:

```text
frame 5040 injected missing 1E1g3->190A0000 scene resolve before 3D5f2
```

The f5040 final/3C2 frames are black-background scenes, not the old white
wedge.  The remaining black layer is already in 3C2/1E1g3 before the
tonemap/bloom chain.

## v226 change

`nfsmw_dk_diag_skip_prepass` is restored to its v223 range:

- pitch 1040 only;
- mode 5 depth-only prepass;
- mode 4 with all colour masks zero;
- RectangleList type 8 still excluded.

All other diagnostics from v220-v224 are disabled in this build
(`no_texture_sign`, `no_stencil`, `depth_always`, `skip_ps55d770` are false).
This restores the v223 HUD behavior and the main-scene prepass fix; the
remaining VS DCB1 material/black layer is still unresolved.

## Output package

`out/package226_revert_hud/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,570,416 | `A007B2889F0B8123C47B1996F1981D9C737BC012C649C9AFD9E880A5B6ABCF25` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 226.  Build successful; not device-tested here.
