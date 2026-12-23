# T3DOTM — v220 depth-ALWAYS diagnostic build

Date: 2026-12-22

## This is a diagnostic, not a fix

The user confirmed testing on real Switch hardware. The Deadpool-nx
`sasrt_renut_deko3d_volume_as_array` LUT workaround is therefore not applicable:
its own comment says it is for the patched Ryubing copy engine that ignores Z,
and the console produces the same picture with a 3D image.  Our Deko renderer
already creates a real `DkImageType_3D` for the UE3 color-grading LUT
(`EFD0`'s S1, 32x32, guest format 6), and v219 logs show that pass running with
no dimension/format fallback warning.

v220 adds only this diagnostic cvar, default **true** for this package:

```text
nfsmw_dk_diag_depth_always
```

It forces `ds.depthCompareOp = DkCompareOp_Always` for every Deko draw after
the guest depth state is decoded.  It does not change depth writes, viewport
Z, texture decoding, the LUT or the presenter.

## How to use the result

Run v220 and report:

1. Do the large black regions in the opening cutscene/gameplay disappear?
2. If they disappear, does the model occlusion/layer order become wrong (the
   expected side effect, as in Vulkan v181)?

Interpretation:

- Black regions disappear but layering is wrong: the remaining black layer is
  a real-depth-value/comparison problem (H1 in the black-layer report).  Do
  not ship this cvar on; the next step is to find the wrong depth values or
  depth-format path.
- Black regions remain: depth comparison is not sufficient.  The next target
  is the texture-sign/gamma decode path (H2), not LUT volume storage.

The diagnostic cvar is in `sdk/src/x360/deko/dibujos.cpp` and can be set false
in a later normal build.

## Output package

`out/package220_diag_depth_always/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,562,224 | `90368B7F7C42AF8B8F29944B02B77128C5CF701B9DA6E219CE9AE2A84852D2E8` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 220.  Build successful; not device-tested here.
