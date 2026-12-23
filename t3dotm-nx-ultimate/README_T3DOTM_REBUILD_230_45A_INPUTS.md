# T3DOTM — v230 45A deferred-lighting input diagnostic

Date: 2026-12-23

## What v229 established

`R18F4S0full` (full 520x296 RGBA8 S0 read at PS 55D770 draw time) has a
valid 480x288 interior that is all zero; the right 40 columns and bottom 8
rows are an uninitialized white border from the readback layout, not scene
content.  The 3-patch `R18F4S0` probe also read 0/192 at gameplay frames.

At the same gameplay frames `D1E1g12full` has content (mean about 91), so the
scene input is not black.  The 45A f0 target is the half-resolution deferred
lighting buffer sampled by the VS DCB1 material group; 45A f5 560/320/160 is
the bloom mip chain.  Earlier notes calling all of 45A "bloom" were
incomplete: f0 is lighting, f5 is bloom.

The 45A f0 lighting pass is drawn several times with `PS 6D58...` (scissors
520x296, 228x194, etc.) and a `blend0 01000844` state.  The blend decodes as
`min(SrcColor, DstColor)`, confirmed against the D3D12 backend's Xenos
blend-op map (op 2 = MIN).  If the 45A clear value is black, min blending
would keep the buffer black; if the clear value is white, the lighting draws
themselves must be outputting black.  v230 collects the input data needed to
tell which.

## v230 change

For the first 12 draws with PS `6D587825F2C1B05C` (45A lighting) or
`9F393D6C968E3A51`, log the VS hash, sampler count, and each sampler's six
fetch words, resolved base, dimension and format under the tag `[v230] 45A`.

Rendering behavior is unchanged from v226/v229: prepass skip is pitch-1040
only, HUD is restored, S0 probes remain.

## What to look for

- If the PS 6D58 sampler bases point at the scene/1E1 buffers and those
  textures exist, the lighting pass has valid inputs; next check the clear
  value and the PS 6D58 output.
- If a sampler points at an empty/dummy/wrong base, the lighting shader is
  sampling the wrong texture.
- A v230 `[v230] 45A PS 6D58... Sx ... base ... dim ... fmt ...` line is the
  key evidence; send the full logs.

## Output package

`out/package230_probe_45a_inputs/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,574,512 | `C0FD8ADDB56C8D7EB8BBEDAA85F235238A794C91909413F11D5A21B81D457600` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 230.  Build successful; not device-tested here.
