# T3DOTM — v229 full-frame draw-time S0 probe

Date: 2026-12-23

## v228 result

v228 captured the correct S0: at PS 55D770 draw time `18F40000` was
`520x296` host RGBA8 (guest format 6), and the three 8x8 `FrameProbe` patches
read `R18F4S0: 0/192` at frames 1800/1920/2040/2160.  Frames 2040/2160 are
gameplay frames with the remaining black layer.

But the three patches are at 25/50/75% of the 520x296 image; in gameplay the
bright character/terrain is on the left/bottom-left, while the right half is
black.  The three patches can all land in black regions, so `0/192` does not
prove the complete 45A bloom image is black.

## v229 change

At the same PS 55D770 draw-time point, copy the complete 520x296 RGBA8 S0 to a
dedicated readback block, and at the end of the frame write:

```text
logs/t3dotm-v85-R18F4S0full-f4800.ppm
```

The PPM is the full 520x296 RGB image (no 4x4 downscale).  It is captured
before the same `18F40000` address is recreated as 264x148 RGBA16F, so it is
the actual S0 the PS 55D770 group samples.  The earlier v228 3-patch probe is
kept.  Rendering behavior is unchanged from v226 (HUD restored, prepass skip
pitch-1040 only).

## How to read it

- `R18F4S0full` is entirely black -> the 45A bloom resolve feeding the
  VS DCB1 group is black; next target is the 45A bloom generation/resolve.
- `R18F4S0full` has content in the left/bottom-left bright areas but the
  group still writes black -> compare those texels with 3C2 black regions and
  inspect the PS 55D770 sampling/constants/VS DCB1 inputs.

## Output package

`out/package229_probe_s0_full/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,574,512 | `D0B9D53388362CE77ED12B92ED0847E08986A775812C80434A61D92C62A3D379` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 229.  Build successful; not device-tested here.
