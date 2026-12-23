# T3DOTM — v221 texture-sign/gamma diagnostic build

Date: 2026-12-22

## v220 result

The user tested v220 on real Switch hardware:

- depth compare forced to ALWAYS changed the model occlusion/layer order;
- the large black regions **remained**.

So H1 (depth comparison rejecting geometry) is not the main cause.  The
depth-ALWAYS cvar is restored to false in this source tree.  v221 keeps the
normal guest depth state.

## v221 diagnostic

v221 adds and enables by default only this diagnostic cvar:

```text
nfsmw_dk_diag_no_texture_sign
```

It clears the per-sampler texture-sign words and gamma/biased masks and
suppresses the shader specialization bits that select gamma, unsigned-biased
or signed decoding.  The textures are then sampled as raw UNORM/SNORM without
the `WfcGammaMask` decode path.

This is the H2 test from the black-layer report.  It is **not a fix**: it will
change colors and materials globally, because gamma/biased/signed textures
are intentionally decoded by the game's shaders.  Do not ship this cvar on.

## How to read the result

- Black regions disappear or clearly change: the texture-sign/gamma decode
  path is involved (H2).  The next step is to find which sampler/sign word is
  wrong, not to leave decoding off.
- Black regions remain exactly the same: the H2 decode path is not the main
  cause; the remaining lead is the scene target/depth-format or another
  per-draw state difference against the Vulkan reference.

## Output package

`out/package221_diag_no_texture_sign/`:

| File | Size | SHA-256 |
|---|---:|---|
| `T3DOTM.nro` | 97,562,224 | `6E26D6A382291FEA710E9B9010AC8410EAD514A5918561C58F6A5DD0B8384F59` |
| `t3dotm-shaders.bin` | 4,006,660 | `48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C` |
| `T3DOTM.toml` | 8,325 | `D6C05322FD27F3D51B56EA7740FE9E60E48847335C5B367561362E7A3B820637` |

Build tag: 221.  Build successful; not device-tested here.
