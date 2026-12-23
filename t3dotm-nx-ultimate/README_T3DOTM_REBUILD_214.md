# T3DOTM WFC layer rebuilt on renut_nx_ultimate_base — build 214

Date: 2026-12-22

## What changed from 213

213 removed the 240 MB heap margin, but the 880.5 MB commit still failed:

```text
BaseHeap::Alloc failed to find contiguous range
[alloc] no contiguous range: heap 40000000 (size 3F000000, page 0x10000)
asked 0x37080000 bytes (14088 pages) ... free 15206 pages (950 MB),
largest free run 11500 pages (718 MB)
```

The new base SDK had reverted three guest-stack allocations to bottom-up. The old
WFC SDK places guest stacks at the top of the 64 KB heap so the large commit can fit
contiguously below them. The following T3DOTM changes were migrated back:

- `sdk/src/system/xthread.cpp` — `XThread::AllocateStack`: top-down;
- `sdk/src/kernel/xboxkrnl/xboxkrnl_memory.cpp` — `MmCreateKernelStack_entry`: top-down;
- `sdk/src/kernel/crt/threading.cpp` — `CreateFiber_entry`: top-down.

213 already had the `BaseHeap::Alloc` 64 KB margin fix and the opposite-direction
retry from the WFC SDK.

## Output package

`out/package214_wfc_on_renut_base/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,418,864 | `4C988F022A0F6137CAB2062C1D40670106E0BD26D85CB1B50B4F9DA8BC1A507B` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 214. The v213 crash logs remain in `out/package213_wfc_on_renut_base/logs/`.

## Status

- v214 build: successful.
- Device/emulator test after this fix: not performed here.
