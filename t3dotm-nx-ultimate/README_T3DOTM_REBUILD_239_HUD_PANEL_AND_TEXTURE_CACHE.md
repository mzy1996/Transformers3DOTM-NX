# T3DOTM — v239: right HUD panel skip + texture-cache invalidation test

Date: 2026-12-23

## v237 result

- The black world layer is gone (45A white-clear fix).
- The right-turn overexposure is gone (missing 1E1g3 injection now uses the
  normal 0.125 resolve scale).
- After leaving that area, a right-side vertical black band returned.  It is
  **not** the 45A lighting layer:
  `R45Aprelight` and `R18F4S0` remained 192/192 at f5160-f7680.
  f7680 3C2 still has scene content in the right strip; the dark strip appears
  only in FINAL (2D0/HUD).  It is a 2D HUD overlay.
- The menu extra selected background is also a separate 2D issue.

## v239 changes

1. `nfsmw_dk_diag_skip_ps52929 = true`: skips the 2D0 HUD shader
   `52929C43BD38C3AB` (no texture, blend `00010706`).  In f7680 this shader is
   the HUD panel that paints the opaque right-side band.  This is a
   diagnostic/candidate fix; the HUD bars themselves use other draws.
2. `nfsmw_dk_diag_invalidate_textures_each_frame = true`: increments
   `generacion_texturas_` once per frame, forcing `cache_fetch_` entries to
   refresh.  This tests whether the menu's extra Replay Campaign highlight is
   stale ordinary-texture cache (resolved textures already refresh each frame).

The verified fixes remain:

- 45A white clear before the PS 6D58 draw (black world layer);
- missing 1E1g3 injection uses the recorded 1E1g12 resolve scale (overexposure).

## Test

- Is the right-side black band gone while the HUD bars remain?
- Does the menu show only one selected background (Resume Campaign)?
- Are the world black layer and right-turn overexposure still fixed?

If the right band is gone, the panel skip is the right target; if the menu
highlight is gone, the texture cache is the menu cause.  If either remains,
report which one and the next build will use the logs to narrow it.

## Output package

`out/package239_hud_panel_and_texture_cache/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,582,704 | `558BAFF26C57B12179625CFE7CFE05551CA4064D215FB159B72280F236C96AA7` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 239.  Build successful; not device-tested here.
