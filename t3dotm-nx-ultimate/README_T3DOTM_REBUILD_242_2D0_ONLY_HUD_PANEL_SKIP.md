# T3DOTM — v242: restrict the PS 52929 skip to the 2D0 HUD panel

Date: 2026-12-23

## v241 result

The car headlights and explosion effects were still missing.  The v237 and
v241 opening-frame probes show v237 had glowing red taillights while v241's
car front lights are dark.  `PS 52929C43BD38C3AB` is not only a 2D HUD panel
shader: the same shader is used for 3C2 light/glow/explosion effects, so the
global skip in v239/v241 removed those effects.

The menu extra highlight remained as well; the v241 `[v241] menu PS F6AF`
logs show the menu composite samples three normal textures (fmt 2) at bases
such as 1F35A000/1F316000/1F2D2000.

## v242 change

`nfsmw_dk_diag_skip_ps52929` now skips PS 52929 **only when the current color
target base is 2D0**:

```cpp
if (ps->huella == 52929C43BD38C3AB && skip_ps52929 &&
    (RB_COLOR_INFO & 0xFFF) == 0x2D0)
  return true;
```

3C2 draws of the same shader (car lights, explosions, glow effects) are
preserved.  The right-side 2D0 HUD panel should still be removed.

The verified fixes remain:

- 45A white clear before PS 6D58 (black world layer);
- missing 1E1g3 injection uses the 0.125 HDR resolve scale (right-turn
  overexposure);
- per-frame texture cache invalidation is off.

The menu extra highlight is still unresolved; v242 keeps the F6AF sampler
logs for the next targeted menu fix.

## Output package

`out/package242_2d0_only_hud_panel_skip/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,586,800 | `E62CB2A8F2A97558516CD09E39FC6E84365F167C71FEBFBC02928CC30B75A173` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 242.  Build successful; not device-tested here.
