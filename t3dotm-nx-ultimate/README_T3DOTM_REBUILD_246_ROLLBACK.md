# T3DOTM — v246: roll back v244/v245 and re-enable all PS 52929 draws

Date: 2026-12-23

## v245 result (user)

- after leaving the starting area the black layer returned, with strange
  textures in the covered regions;
- menu, effects and lights were not restored.

## What v245 logs show

- `D45Ag5_320/560/160` are still 0/192 at f3600-f4320: the v244 change did
  not restore the 45A f5 bloom chain;
- v243 already had two 45A f5 560 draws, so the v244 premise (the v231 rule
  was skipping the bright-pass) was wrong; loosening the rule instead let
  extra mode-5/pitch-560/280 draws through, which is the likely source of the
  strange textures/black layer in v245;
- v245's per-frame menu depth clear did not fix the menu.

## v246

v246 rolls back those two experiments:

- restore the v231 prepass skip condition
  `modo_edram == 5 && (pitch == 560 || pitch == 280)`;
- `nfsmw_dk_diag_clear_menu_depth_each_frame=false`;
- `nfsmw_dk_diag_skip_ps52929=false` (all PS 52929 draws run again, so no
  2D lens/flare/glow draw is removed).

Kept from the earlier confirmed fixes:

- 45A white clear before PS 6D58 (black layer in the tested starting area);
- missing 1E1g3 injection at the 0.125 resolve scale (right-turn
  overexposure);
- R8 per-frame texture recheck off.

This is a regression rollback/stable baseline, not a claim that the menu or
the bloom/effects are fixed.  The menu extra highlight is still the
`PS A40DE58E34A56FF5` per-item alpha/depth problem; the bloom chain still
needs a real fix.

## Output package

`out/package246_rollback_v244_v245/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,586,800 | `8EEF4039AECFB23A6B74BF117ABBA5076D7CAB52B4457C224EBE87EBAD29F5D8` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 246.  Build successful; not device-tested here.
