# T3DOTM — v235 combined test: 45A white clear + TextureSign/gamma off

Date: 2026-12-23

## Overexposure localization

The v233 overexposure frames (user screenshots at 10:58:44 and 10:58:57)
show bright/white cliffs and sky with black tree silhouettes.  Probe data:

| frame | 3C2 mean | FINAL mean | D1E1g12 mean | D3D5g2 mean |
|---|---:|---:|---:|---:|
| 3000 | 17.6 | 15.1 | 92.5 | 7.6 |
| 3120 | 22.4 | 40.2 | 92.5 | 22.0 |
| 3240 | 39.3 | 66.6 | 92.5 | 37.1 |
| 3360 | 60.2 | 99.2 | 92.5 | 55.8 |
| 3480 | 68.2 | 113.8 | 92.5 | 64.3 |

`D1E1g3 == 3C2`; the scene itself becomes brighter.  The 3D5f2 tonemap UBO is
identical at every frame, so the overexposure is not a changing exposure/UBO
parameter or the missing-1E1g3 white-wedge path.  The `injected missing
1E1g3->190A0000` workaround fires at f2760/2880/3120/3240/3360/3480 and the
1E1g12 target remains constant.

The previous v221 diagnostic disabled TextureSign/gamma decoding and reported
that the black layer remained; the overexposure was not reported after that
test.  v221's cvar was later restored to false.  v235 re-enables that
diagnostic together with the v234 45A white-clear experiment.

## v235 changes

1. `nfsmw_dk_diag_45a_clear_white = true`: v234 clear-after-bind experiment
   (white clear immediately before the PS 6D58 45A lighting draw submission).
2. `nfsmw_dk_diag_no_texture_sign = true`: TextureSign/gamma/biased decoding
   suppressed for this test.
3. v231 true 3D5 prepass skip and v230/v232/v228 probes remain.

Both changes are diagnostic candidates, not yet verified fixes.  Test both
effects in one run:

- Does the black layer disappear (45A clear hypothesis)?
- Does the 180-degree cliff/sky overexposure disappear (TextureSign/gamma
  hypothesis)?
- Does the HUD stay visible?

If only one changes, report which; next step will refine that one to a
targeted fix instead of a global diagnostic.

## Output package

`out/package235_clear45a_and_no_texture_sign/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,578,608 | `98622CC13AF0023B63877CE6A9611608D000C990144CF71FC36EA7EBF3C4F785` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 235.  Build successful; not device-tested here.
