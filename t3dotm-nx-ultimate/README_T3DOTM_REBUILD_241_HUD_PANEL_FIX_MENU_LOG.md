# T3DOTM — v241: revert per-frame texture invalidation; keep HUD panel skip; menu sampler log

Date: 2026-12-23

## v239 regressions

The user reported on v239:

- the right-side HUD panel black band was fixed in the tested area, but a black
  layer returned in the next scene without missing modeling;
- the opening transport-aircraft cutscene lost the car's headlights (the
  Xenia reference shows bright white headlights, blue lens flare, red
  taillights);
- in-game explosion effects disappeared;
- the menu extra Replay Campaign highlight remained.

The v239 per-frame `generacion_texturas_++` cache invalidation is the likely
cause of the lost dynamic light/explosion effects: it invalidated normal
texture entries every frame.  `PS 52929` is a 2D0 HUD shader and should not
affect 3D car lights/explosions.

## v241 changes

- `nfsmw_dk_diag_invalidate_textures_each_frame = false`: restore the normal
  texture cache behavior (v240/v241).
- Keep `nfsmw_dk_diag_skip_ps52929 = true` for the right-side HUD panel test.
- Keep the confirmed 45A white-clear black-layer fix and the 0.125-scale
  missing-1E1g3 injection fix for the right-turn overexposure.
- Add first-8-draw logging for the menu composite PS `F6AFAEAD7D170F51`:
  `[v241] menu PS F6AF ... Sx ... base ... dim ... fmt ...`.

The menu extra highlight is not fixed yet.  The v241 log identifies the three
menu texture layers so the next build can target the stale/wrong highlight
layer instead of changing global texture caching.

## Test

- Do the car headlights/taillights and explosion effects come back?
- Is the right HUD panel band gone in the tested area, and what happens in
  the next scene?
- Send the `[v241] menu PS F6AF` lines and menu screenshot if the extra
  highlight remains.

## Output package

`out/package241_hud_panel_fix_menu_log/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,586,800 | `B69C945131A58DD73094749144726364D8C69C7EA36868355371460A5335F8E0` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 241.  Build successful; not device-tested here.
