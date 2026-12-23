# T3DOTM — v237: missing-scene injection uses the normal resolve exp_bias scale

Date: 2026-12-23

## Root cause of the right-turn overexposure

Normal resolves scale HDR color by `2^exp_bias`:

```cpp
const float escala = std::exp2(float(exp_bias));
Copiar3D(..., escala);
```

For the 1E1g3 scene resolve the guest's `dest_info` is `003DF001`; decoding
the 6-bit signed exp_bias gives **-3**, so the normal scale is **0.125**.

The v95 missing-scene injection (the workaround for the missing
1E1g3 resolve before 3D5f2) called:

```cpp
Copiar3D(*escena, 0, 0, 1040, 592, it->second.imagen, 0, 0, 1.0f);
```

That is 8x too bright.  The overexposure therefore occurs exactly on frames
where the guest skips the 1E1g3 resolve and our injection replaces it; this is
the right-turn 90-180 degree condition and the historical v96/v97 "8x
overexposure" signature.  v233/v236 logs confirm `injected missing 1E1g3`
around the bright frames.

## v237 change

Record the actual `escala` of the 1E1g12 resolve in
`escala_ultima_resuelta_1e1g12_`, then use that same scale for the injected
1E1g3 -> 190A copy:

```cpp
Copiar3D(*escena, 0, 0, 1040, 592, it->second.imagen, 0, 0,
         escala_ultima_resuelta_1e1g12_);
```

The injection log now prints the scale.  At the observed gameplay frame it
should print `(scale 0.125)` instead of using 1.0.

The verified black-layer fix (45A white clear at draw submission) remains.
`nfsmw_dk_diag_no_texture_sign` is back to false (normal TextureSign/gamma).
The v231 3D5 skip and diagnostic probes remain.

The menu's extra Replay Campaign highlight is still a separate unresolved
2D issue; this build does not change it.

## Test

- Is the black layer still gone?
- Does the right-turn 90-180 degree overexposure disappear or become normal?
- Check the injection log line: `injected missing 1E1g3... (scale 0.125)`.

## Output package

`out/package237_blackfix_overexposure_scale/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,582,704 | `DCD7E32D91E30A0CBEB334600F14E30D1010390AE246092106A17A3950A23A7B` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 237.  Build successful; not device-tested here.
