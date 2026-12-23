# T3DOTM — v222 stencil-test diagnostic build

Date: 2026-12-23

## v220 / v221 results

- v220 (depth compare forced to ALWAYS): model occlusion/layer order broke, but the
  black regions remained.
- v221 (real depth, all TextureSign/gamma decoding disabled): the black regions
  remained, including the opening aircraft-exterior background.

So neither depth comparison (H1) nor texture-sign/gamma decode (H2) is the main
cause.  The depth-ALWAYS and no-sign cvars are restored to false in this source
tree.

## v222 diagnostic

v222 enables by default only this diagnostic cvar:

```text
nfsmw_dk_diag_no_stencil
```

It sets `stencilTestEnable = false` for Deko draws after decoding the guest
depth/stencil state.  Real depth comparison, depth writes, color writes and
TextureSign/gamma decoding remain the normal ones.

This is **not a fix**: it changes stencil-masked effects and can draw geometry
that the game intended to mask out.  Do not ship this cvar on.

## How to read the result

- Black triangular regions disappear or clearly change: stencil-test state is
  involved.  The next step is to audit the stencil compare/write mapping and the
  guest stencil buffer contents, not to leave the test disabled.
- Black regions remain: stencil is not the cause; the next Deko-specific target
  is the vertex/index or primitive path (the black areas have triangular
  boundaries).

## Output package

`out/package222_diag_no_stencil/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,566,320 | `242FDC76C34CF8AB8ECBBD365B419C462FB480BE2A8BB55B82A0F601E42AFCE4` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 222.  Build successful; not device-tested here.
