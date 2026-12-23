# T3DOTM — v247: disable the newer prepass skip; return to package210 effect draw behavior

Date: 2026-12-23

## Reference

The user reports that WFC `package210_deko_all_depth_clear` still had normal
in-game explosion effects (car lights not remembered).  Its NRO has no
`nfsmw_dk_diag_skip_prepass`, `nfsmw_dk_diag_skip_ps52929`,
`nfsmw_dk_diag_clear_menu_depth_each_frame`, or
`nfsmw_nativo_r8_cada_fotograma` strings.

The newer ultimate Deko port added `nfsmw_dk_diag_skip_prepass=true` in v223
(a XMOW/gears2 workaround).  That default skips prepass draws that
package210 still drew, which is the most likely reason the old package210
shows explosion effects while the migrated base build does not.  v244 only
loosened one branch of that rule and did not restore the bloom chain; v245
then produced black-layer/strange-texture regressions.

## v247

- `nfsmw_dk_diag_skip_prepass=false` (the new Deko prepass skip is off;
  prepass draws run as in package210);
- v244/v245 experiments remain rolled back;
- `skip_ps52929=false`, per-frame menu depth clear off, R8 recheck off;
- keep the confirmed 45A white-clear black-layer fix and 1E1g3 0.125-scale
  overexposure fix.

This is a candidate restoration based on the package210 reference, not a
device-verified fix.  The menu A40DE issue and the 45A f5 zero readings are
still open.

## Output package

`out/package247_no_prepass_skip/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,586,800 | `788B9221E72B6D9107540B5E49A0CA6E1FA6FC41B6C5FF173F761298C35F57E5` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 247.  Build successful; not device-tested here.
