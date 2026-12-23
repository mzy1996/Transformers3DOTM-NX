# T3DOTM — v243: refresh dynamic R8 menu textures every frame

Date: 2026-12-23

## Menu investigation

The menu composite `PS F6AFAEAD7D170F51` samples three dynamic R8 (guest
format 2) textures:

- S0: 1280x720, pitch 1280, swizzle A00
- S1/S2: 640x360, pitch 768, swizzle A00

The two sets of bases alternate (1F35A000/1F316000/1F2D2000 and
1F4C3000/1F47F000/1F43B000), i.e. double-buffered menu layers.

Deko's texture log contains:

```text
la MUESTRA de la textura 18120000 1024x1024 formato 2 ... no vio un cambio
que la huella completa si ...
```

This is direct evidence that the sampled-fingerprint optimization can miss
changes in dynamic R8 textures.  The menu layers are exactly such R8 dynamic
textures; a stale upload can leave the old "all items highlighted" frame on
screen.  The previous v239 global sampler-cache invalidation did not force
the texture upload cache (`texturas_`) to recheck/reupload.

## v243 change

Add `nfsmw_nativo_r8_cada_fotograma=true`: for `DkImageFormat_R8_Unorm`
textures, clear `textura.intervalo`/`textura.siguiente` before the normal
upload check, forcing a full recheck and reupload once per frame.  This is
limited to R8; all other texture cache behavior is unchanged.

v242's other changes remain:

- `PS 52929` is skipped only when the target is 2D0 (HUD panel), not in 3C2
  (car lights/explosions);
- per-frame global texture cache invalidation is off;
- 45A white-clear black-layer fix;
- missing 1E1g3 injection uses the 0.125 resolve scale.

## Test

- Does the menu now show only the currently selected item's background?
- Do car lights/explosion effects come back?
- Is the right HUD panel black band gone while the world black layer and
  right-turn overexposure remain fixed?

## Output package

`out/package243_r8_menu_refresh/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,586,800 | `DACD4274840B46539F12F102C813EB6E9F60C3FDE49BBDAB7FEE66625820DC8B` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 243.  Build successful; not device-tested here.
