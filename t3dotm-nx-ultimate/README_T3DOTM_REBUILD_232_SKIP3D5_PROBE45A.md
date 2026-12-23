# T3DOTM — v232 true 3D5 prepass skip + 45A pre-light probe

Date: 2026-12-23

## Corrections established while testing

- v225 did **not** skip the 3D5 prepass: those prepasses are RectangleList
  (type 8), and the v225 `tipo_prepass != 8` guard excluded them.  The v225
  log still has `D=3D5f1 pitch=560 mask=0000` passes.
- 45A f0 is the half-resolution **deferred-lighting** buffer sampled by the
  VS DCB1 material group.  45A f5 560/320/160 is the bloom mip chain; f0 is
  not bloom.
- 45A f0 uses `PS 6D58...` (several light draws, PCF-heavy S1 sampling) and
  `blend0 01000844`, which decodes as `min(SrcColor, DstColor)` (confirmed
  against the D3D12 backend's Xenos op map, op 2 = MIN).
- v229's full `R18F4S0full` valid interior is black; the white border is a
  readback-layout artifact.  v228's 3-patch `R18F4S0` also read 0/192.
- `D1E1g12full` has content at the same frames, so the scene/bloom input is
  not globally black.

## v232 changes

1. v231 true 3D5 prepass skip: before the v223 condition,
   `modo_edram == 5 && (pitch == 560 || pitch == 280)` returns true,
   including RectangleList type 8.  The v223 pitch-1040 scene skip remains;
   mode-4 HUD draws are not skipped.
2. v230 logging: first 12 draws with PS `6D58...` / `9F39...` print all
   sampler fetch words, resolved base, dim and fmt (`[v230] 45A`).
3. v232 clear probe: before the first PS `6D58...` lighting draw on a probe
   frame, sample the 45A f0 target (520x296 viewport) with `FrameProbe` under
   the stage name `R45Aprelight`.

## What to look for in logs

- `R45Aprelight: N/192 sampled pixels with nonzero RGB`
  - nonzero/white-ish: the A4A9 clear is not black; PS 6D58 lighting output
    is turning it black.  Look at the `[v230] 45A` sampler bases.
  - 0/192: the 45A clear itself is black; min blending can never brighten it.
- `[v230] 45A PS 6D58... S0/S1/S2 ... base ... dim ... fmt ...`: shows which
  textures the deferred lighting pass reads.  S1 is used for the many-tap
  PCF samples and is the prime suspect if the lighting output is black.
- Whether the black layer disappears with the true 3D5 prepass skip (v231).

The HUD should remain visible (no mode-4 skip).  The menu's extra
Replay Campaign highlight is a separate 2D menu issue and is not fixed here.

## Output package

`out/package232_skip3d5_probe45a/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,574,512 | `FDF35CD859222282F8AEA88479853D007CB4C9ED8AE1EAE47C7D3A3E2280008D` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 232.  Build successful; not device-tested here.
