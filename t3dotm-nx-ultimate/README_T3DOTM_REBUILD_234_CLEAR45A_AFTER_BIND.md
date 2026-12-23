# T3DOTM — v234 white clear after the 45A target is rebound

Date: 2026-12-23

## v233 result

The black layer remained.  The log confirms `v233 45A clear-white` ran every
frame (starting frame 1936), but `R45Aprelight` was still `0/192` on all
probe frames.  The clear was issued too early: in `Dibujar` it ran before
`EmpezarPase` rebound the 45A target for the lighting pass, so the target
rebind overwrote/reset the clear.

The user also supplied screenshots of the sudden overexposure position:
the bright sky/cliffs are overexposed while the tree silhouettes and black
ground layer are still present.  This is the historical 180-degree
overexposure symptom; it is separate from the black layer.

## v234 change

The experimental white clear and the `R45Aprelight` probe are moved to the
actual draw submission, immediately before `dkCmdBufDraw`/`DrawIndexed`.
They trigger only when:

- `ps->huella == 6D587825F2C1B05C`;
- `RB_COLOR_INFO` base is `45A`;
- color mask has a nonzero channel.

This ensures the clear is issued after the lighting pass has bound 45A and
before the PS 6D58 lighting draw.  It is still a diagnostic cvar
`nfsmw_dk_diag_45a_clear_white` (default on in v234).

## What to look for

- `R45Aprelight` becomes nonzero/white -> the clear now took effect.
- If the black layer disappears, the root cause is confirmed as the black
  45A clear combined with min blending; the final fix will replace the
  experimental clear with the correct clear behavior.
- If `R45Aprelight` is white but the black layer remains, the PS 6D58
  lighting output itself is black; next inspect the `[v230] 45A` inputs and
  the shadow/PCF path.

## Output package

`out/package234_clear45a_white_after_bind/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,578,608 | `328C9EAF6984820926EC526B538433F78954DAF3B17647CDD96F8FCD23A447A7` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 234.  Build successful; not device-tested here.
