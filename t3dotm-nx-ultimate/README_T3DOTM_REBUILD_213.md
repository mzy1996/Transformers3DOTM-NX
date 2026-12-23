# T3DOTM WFC layer rebuilt on renut_nx_ultimate_base — build 213

Date: 2026-12-22

## What changed from 212

212 crashed during loading with:

```text
BaseHeap::Alloc page count too big for requested range
[alloc] page count too big: heap 40000000 (size 3F000000, page 0x10000)
asked 0x37080000 bytes (14088 pages) ... range 40000000-6FFFFFFF (pages 0-12287)
```

The new base SDK did not yet carry the WFC T3DOTM fix in `sdk/src/system/xmemory.cpp`.
The 64 KB guest-virtual heap was reserving 240 MB at its top for thread stacks, leaving
only 768 MB of its allocation range; T3DOTM commits `0x37080000` bytes (880.5 MB) in
one call. The fix, already present in the WFC SDK, was migrated:

- for the 64 KB heap, do not subtract the old 240 MB thread-stack margin;
- if the requested allocation direction fails, retry the same range in the opposite
  direction before returning failure.

This matches the existing T3DOTM/WFC memory fix; the old successful v210 run used it.

## Build

- Upstream base: `renut_nx_ultimate_base` `5c5e409a`
- T3DOTM WFC layer and Deko3D renderer from the current WFC project
- Host generator: new base SDK `sdk/out/win-amd64/rexglue.exe`
- Code generation: 629 files, 55.3 s, using the new base SDK
- Switch target: `out/switch-wfc/t3dotm.nro`, build tag 213
- Private libnx 4.9 sysroot used: `wfc/out/devkitpro-libnx49/libnx`

## Output package

`out/package213_wfc_on_renut_base/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,418,864 | `A2078617D437355B54A6EBF5F2E034A0B62746D0E6F0C3266FB26B834B7F53B0` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

The v212 crash logs remain in `out/package212_wfc_on_renut_base/logs/`.

## Status

- v213 build: successful.
- Device/emulator test after this fix: not performed here.
