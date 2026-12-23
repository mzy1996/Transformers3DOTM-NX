# T3DOTM — v225 extended UE3 scene-prepas skip

Date: 2026-12-23

## What v224 showed

Skipping only PS `55D770DA1704CC4E` was effective at the draw level (the
`[v224] PS 55D770` logs appeared and no PS 55D770 draw was submitted), but the
black layer remained.  The v224 checkpoint at frame 4800 still dropped:

```text
3C2@250: 64/192
3C2@275: 51/192
```

At the new draw 275 the material was `PS 53E10BF6E65CA939` with the same
`VS DCB1FACD81238144`; the group also includes `AD97EC3036240EB1` and
`B550F385F2471748`.  So the target is the whole VS DCB1 material group, not one
PS.

The five PS 55D770 fetch constants show:

- S0: `520x296`, guest format 6, fetch base `18F40000`;
- S1/S2: DXT5 (format 20);
- S3/S4: DXT1 (format 18);
- all are 2D (`dim 1`), so there is no unsupported 3D texture or dummy here.

`18F40000` is not an authored texture: it is the resolve destination of EDRAM
base `45A`:

```text
copy-call: ... src_info 0000045A dest_base 18F40000 ...
```

Base 45A is the half-resolution lighting/AO buffer sampled by the VS DCB1
material group.  The 45A lighting pass tests against the downsampled `3D5`
depth target (`pass-begin C0=45Af0 D=3D5f1 pitch=560`), and v223 skipped only
the pitch-1040 scene prepass.  The pitch-560/280 `3D5` and pitch-520 `000`
depth-only prepasses were still being drawn.

## v225 diagnostic

`nfsmw_dk_diag_skip_prepass` now skips mode-5 depth-only prepasses and
mode-4/all-colour-mask-zero masked prepasses at every pitch (still excluding
RectangleList type 8).  The `nfsmw_dk_diag_skip_ps55d770` diagnostic is off
again, so the full VS DCB1 material group is drawn.

This tests whether the remaining black layer is the 45A lighting buffer made
incomplete by the downsampled `3D5` depth prepass.  If the black patches
disappear, the next step is to narrow the skip to the exact 3D5 prepass rather
than all pitches.  If they remain, the next target is the 45A lighting
accumulation pass itself.

This remains a diagnostic candidate, not a confirmed final fix.

## Output package

`out/package225_diag_all_prepass/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,570,416 | `4D9025E97ECEC574ECC0D08E2A0C929CFF60AE958C44EC342707E6BB66453599` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 225.  Build successful; not device-tested here.
