# T3DOTM — v248: keep pitch1040 prepass skip, remove pitch560/280 skip

Date: 2026-12-23

## v247 result

Disabling all `skip_prepass` broke the previously working transport-aircraft
exterior: at f2040 the aircraft is rendered on a pure black background instead
of the sky/clouds.  The v247 log also still shows the 45A f5 mip chain zero,
so the full disable did not fix bloom either.

Therefore the pitch-1040 prepass skip is needed for the aircraft exterior
scene and must stay enabled.

## v248

- `nfsmw_dk_diag_skip_prepass=true`;
- keep only the pitch-1040 prepass rules (depth-only and color-mask-zero);
- remove the `modo_edram == 5 && (pitch == 560 || pitch == 280)` skip
  entirely.  v244's color-mask-zero version still skipped depth-only
  explosion/bloom prepasses; v247 removed both rules and broke the plane.
- v244/v245 experiments stay rolled back, PS52929 skip is off, R8 recheck
  is off.
- keep the 45A white-clear black-layer fix and 0.125-scale missing-1E1g3
  injection fix.

This is a candidate; not device-tested here.  Menu A40DE remains open.

## Output package

`out/package248_selective_prepass_skip/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,586,800 | `66CC1EFB6234C9E0FF9E4C46C2C6FF5EC8E5A8416AFC5E4977E802EEEBF72203` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 248.  Build successful; not device-tested here.
