# T3DOTM — v228 S0 probe at PS 55D770 draw time

Date: 2026-12-23

## v227 probe was invalid

The v227 `R18F4full` full-frame probe captured `264x148 fmt32` at the end of
the frame, not the `520x296 fmt6` texture that PS 55D770 samples.  The
address `18F40000` is recreated many times per frame: first as 520x296 RGBA8
(the bloom resolve), then as 264x148 RGBA16F, then back again.  By the time
the end-of-frame full probe ran, it held the 264x148 RGBA16F version.

## v228 change

Inside the PS 55D770 draw path in `dibujos.cpp`, once per probe frame, read
S0 through `TexturaResuelta(0x18F40000)` **at draw time**, while it is still
the 520x296 RGBA8 resolved texture.  `FrameProbe::Record` samples three 8x8
patches of that image (192 pixels) under the stage name `R18F4S0`.

Log lines to expect:

```text
[v228] PS 55D770 S0 probe: dir 18F40000 520x296 fmt 6
T3DOTM frame 4800 R18F4S0: N/192 sampled pixels with nonzero RGB
```

Rendering behavior is unchanged from v226/v227 (pitch-1040 prepass skip only,
HUD restored, other diagnostics off).

## Interpretation

- `R18F4S0` has nonzero RGB in the sampled patches: the 45A bloom resolve is
  not all-black; the PS 55D770 group is turning a non-black input into the
  black 3C2 layer.
- `R18F4S0` is 0/192: the S0 input itself is black in those patches; next
  target is the 45A bloom mip generation/resolve.

The probe is only 192 sampled pixels, not a full-frame dump; a nonzero count
means the input is not globally black, while zero makes a black input likely.

## Output package

`out/package228_probe_s0_drawtime/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,570,416 | `51169763A9E158B3D64B5EEEA5A4DA797586C62D06FDEB7CD43A460776CBD4E3` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 228.  Build successful; not device-tested here.
