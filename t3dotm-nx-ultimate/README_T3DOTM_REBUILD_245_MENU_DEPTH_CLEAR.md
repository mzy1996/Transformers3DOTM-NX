# T3DOTM — v245: clear the menu 2D0 depth once per frame

Date: 2026-12-23

## Menu finding

The menu extra highlights come from `PS A40DE58E34A56FF5`, not from the
earlier `PS F6AFAEAD7D170F51` / R8 texture path.  At f840/960/1080 the menu
has six pairs of:

```text
C0=000f0 D=000f1 pitch=1280 mask=0000   depth-only prepass
C0=2D0f0 D=000f1 pitch=1280 mask=000F   A40DE additive glow, depth test
```

The depth target is base `000`, format `1`, pitch `1280`.  Deko clears a
depth target only when `PrepararDestino` creates it (and `BorrarFilas` only
when a depth clear is explicitly requested).  This menu target is reused
without clearing, so the depth written for the previously selected item
stays in the buffer.  The old item's additive glow keeps passing the depth
test after the selection moves: f840 one bar, f960 two, f1080 several.

Xenia's reference confirms that only the current selection has the white
bar.

## v245 change

`nfsmw_dk_diag_clear_menu_depth_each_frame=true`: in `EmpezarPase`, on the
first pass each frame that binds the menu depth target (`base 000`, format 1,
pitch 1280), clear its depth to 0 once.  Other 3D depth targets are not
touched.

This is layered on v244:

- 45A f5 bloom bright-pass restored (bloom/lens flare/explosion glow);
- 2D0-only `PS 52929` skip;
- 45A white-clear black-layer fix;
- 0.125-scale missing-1E1g3 injection;
- R8 per-frame texture recheck off.

## Output package

`out/package245_menu_depth_clear/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,586,800 | `E1EE5FE3C54EF9B17BC0895440D2097ABFF24979178FC2F29AFD8E57AB9B9937` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 245.  Build successful; not device-tested here.
