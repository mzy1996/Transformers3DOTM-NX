# VulkanWfc rewrite implementation status

Goal `goal-3dbc527b-ec35-4907-917e-7d679d293a81` (execution phase).

## Validated foundation (v104–v112, hardware logs)

- 251 WFC SPIR-V modules load on NVK.
- 41 vertex shaders' implicit DXC `$Globals` UBOs are relocated in memory from set0 binding0
  (which conflicts with pixel `g_S0_Textura`) to set2 binding0; descriptor layout has a
  `globals` UBO set at set2.
- `WfcVkDescriptorLayouts`: set0 textures, set1 samplers, set2 `$Globals` UBO, set4 three
  dynamic UBOs. Descriptor-set update/bind and the real final-composition VS+PS draw were
  verified with 64×64 readbacks.
- v112: all probes PASS; the v111/112 fixes removed the NVK device-loss.
- v113: startup probes off by default (`T3DOTM_VULKAN_PROBES`, default OFF); ownership-transfer
  pipeline OOM is no longer cached as a permanent failure in the old path.
- v113/v114 are still the old `VulkanCommandProcessor` path. They are NOT the new backend.

## New backend (current work)

`t3dotm-wfc/vulkan-wfc/vkwfc_renderer.{h,cpp}`: `VulkanWfcRenderer` now implements the
`rex::x360::DestinosNativos` interface (the same four high-level calls the WFC
`SwitchCommandProcessor` uses: `Dibujar`, `Copiar`, `Presentar`, `RampaGamma`).
It owns a `ShaderPack` and `WfcVkDescriptorLayouts`, initializes them on the live
`VulkanDevice`; draw/copy/present methods are explicit stubs for now. v114 compiled it into the
Vulkan build (`[17/17] Linking...`, exit 0). Not enabled in main and not a gameplay build.

Round 2 (v115 internal build): `vkwfc_graphics_system.{h,cpp}` adds
`VulkanWfcGraphicsSystem` (VulkanProvider `Create(true, with_presentation)`) and
`VulkanWfcCommandProcessor` (the thin WFC glue copied from `SwitchCommandProcessor`, but owning
`VulkanWfcRenderer`, not deko `RenderDk`). It compiles and links with
`-DT3DOTM_VULKAN_WFC_BACKEND=ON` and with the default OFF; when ON, `main.cpp` clears
`config.gpu_plugin` and creates this GraphicsSystem instead of the xenos plug-in. The flag is
OFF in the shipped build because the renderer's draw/copy/present are still stubs (black screen).
Cleanup #8 was applied at v115: v111 removed; nodes v112/v113 archived.

Round 3 (same v115 internal build): `vkwfc_image.{h,cpp}` adds the first resource-layer piece,
`WfcVkImage` + `CreateWfcVkImage` / `DestroyWfcVkImage`: VkImage + device-local VkDeviceMemory +
VkImageView, 2D/3D/cube view types, mip/layer ranges, depth/stencil aspect selection, child-first
destroy. This is the substrate for mapping WFC target keys to Vulkan images.

Round 4 (same v115 internal build): `vkwfc_formats.{h,cpp}` copies RenderDk's accepted guest
color-target / resolved-texture format map to VkFormat (unsupported -> VK_FORMAT_UNDEFINED so
callers reject), D24S8 for both guest depth formats, and the exact target key
`(base << 20) | (format << 16) | pitch` / height formula used by RenderDk. Both files compile into
the Vulkan WFC build.

Round 5 (same v115 internal build): `vkwfc_render_targets.{h,cpp}` adds `WfcVkTargetCache`
(color + depth maps keyed by `WfcVkTargetKey`; unsupported formats and zero pitch reject with a
diagnostic just like RenderDk). `VulkanWfcRenderer` now owns it: created after the descriptor
layout in Initialize, Shutdown before layouts in the destructor; `target_cache()` getter exposes
the table. This is ready for Copiar/Dibujar to request target images.

Round 6 (same v115 internal build): `vkwfc_commands.{h,cpp}` adds `WfcVkCommandRecorder`
(persistent primary command buffer in a transient pool; Begin resets pool + starts one-time
submit; SubmitAndWait ends, submits on graphics queue, waits fence; records are serialized with the
SDK queue lock). `VulkanWfcRenderer` now owns the recorder and destroys it before target images
and layouts. Compiles and links; resource creation + clear operations can now be recorded.

Round 7 (same v115 internal build): `vkwfc_image` tracks the current `VkImageLayout`;
`vkwfc_rt_ops.{h,cpp}` adds conservative full-subresource layout transitions (aspect mask knows
D24S8 stencil), full-image color clear (`vkCmdClearColorImage`) and depth/stencil clear
(`vkCmdClearDepthStencilImage` resolved through vkGetDeviceProcAddr because the SDK's fixed
Function table omits that core 1.0 entry point). Images end in TRANSFER_DST_OPTIMAL after a clear.
Compiled and linked.

## Next implementation steps

1. New `VulkanWfcGraphicsSystem` + `VulkanWfcCommandProcessor` (copy the thin WFC glue from
   `t3dotm-wfc/switch/graphics.cpp`, replace `RenderDk` by `VulkanWfcRenderer`). Flip only
   `T3DOTM_VULKAN_GRAPHICS` build's `OnPreSetup` when the first frame path is ready.
2. (next) Render-target layer: `VkImage` per WFC RT key (base, format, pitch), view/format map from
   `FormatoHostDestinoColor`, clear/resolve/copy via own command buffer; `Copiar` first.
3. Present: read the final resolved texture and give it to the existing Vulkan presenter
   (guest output image / frontbuffer) — `Presentar`.
4. First draw path: vertex fetch + UBO rows + descriptors + dynamic rendering, then all 942
   menu draws. Gate: 1280×720 menu >10 fps; then batch/cache to 60.

## Constraints

- Do not touch the deko3d v97 build (out/switch) or its shader pack.
- Do not ship startup probe builds again; probes stay OFF at runtime.
- Cleanup every 5 WFC-method versions (next at v115).
Round 8 (same v115 internal build): first real renderer operation. `WfcVkCmdClearColorRect` /
`WfcVkCmdClearDepthStencilRect` use a short dynamic-rendering pass (`LOAD` + `vkCmdClearAttachments`)
so only the guest copy rectangle is cleared. `vkwfc_renderer_copiar.cpp` ports the copy rectangle
decoder (fetch vertices, GpuSwap, fixed-16.8, scissor/offset clamping, 8px align) and the
RB_COLOR_CLEAR -> float decoder from RenderDk. `VulkanWfcRenderer::Copiar` now creates/fetches the
color or depth target, transitions it, records the rect clear and submits/waits using the recorder.
Color resolve copy, depth resolve copy and the deferred-clear/sky ordering are NOT implemented
yet (the clear-only milestone logs them once); Presentar/Dibujar remain stubs. Builds+links.

Round 9 (same v115 internal build): `vkwfc_readback.{h,cpp}` adds host-visible coherent staging
buffer create/destroy and image->buffer readback (transition to TRANSFER_SRC + one mip/layer
copy). `vkwfc_clear_probe` (compiled always, invoked only by T3DOTM_VULKAN_PROBES) creates a
64x720 RGBA8 target through WfcVkTargetCache, full-clears it to zero, rect-clears [8,8)-[24,24)
to red through dynamic rendering, copies back, and checks center=255,0,0,255 with outside/right
edge zero. Probe configuration (ON) and default (OFF) both compile+link; no hardware run of this
probe yet (both final builds have probes OFF).

Round 10 (same v115 internal build): `vkwfc_resolved_textures.{h,cpp}` adds the resolved-texture
cache (base -> WfcVkImage + size + guest format + written/rb_swap flags). `VulkanWfcRenderer`
owns it. `Copiar` now does a basic color resolve before the clear: exact RenderDk address/size
calculation (`rb_copy_dest_base` + DesplazamientoMosaico2D, 32-pixel base/offset), rejected
3D/array and unsupported-format checks, same-format `vkCmdCopyImage` or cross-format
`vkCmdBlitImage` (nearest; fetched through vkGetDeviceProcAddr because the SDK function table
lacks both commands). Marks resolved->written and bumps its version. Still missing vs RenderDk:
exp_bias resize/scale resolve shader (skipped, logged once), lazy frontbuffer, small readbacks
(LeerResuelta into guest memory), banded/partial clears, depth resolve, sky ordering.

Round 11 (same v115 internal build): `vkwfc_renderer_presentar.cpp` replaces Presentar's stub.
It picks the resolved texture at Swap's frontbuffer base (mask 0xFFFFF000 & 0x1FFFFFFF) or the
newest written resolved as a fallback, calls VulkanPresenter::RefreshGuestOutput, and inside the
callback blits the resolved image to the guest-output image (kGuestOutputFormat A2B10G10R10) with
vkCmdBlitImage, transitions it to SHADER_READ_ONLY_OPTIMAL (kGuestOutputInternalLayout) and submits
via WfcVkCommandRecorder. No gamma ramp/FXAA/lazy-frontbuffer/RB-swap yet. Compiled+linked.

Round 12 / v116: first runtime-test build. Build 116 with T3DOTM_VULKAN_WFC_BACKEND=ON and
T3DOTM_VULKAN_PROBES=OFF (new GraphicsSystem actually selected; old xenos VulkanCommandProcessor
not created). Added a dynamic-rendering capability check in VulkanWfcRenderer::Initialize and fixed
stencilAttachment for D24S8 rect clears. Package: T3DOTM_wfc_method_116_vulkan_wfc.zip; README
explains Dibujar is still a stub so the image is expected incomplete/black. Need hardware log to
verify Initialize/clear/resolve/Presentar; new backend operation not yet hardware-confirmed.

Round 13 (after v116 was shipped, v116 build flags unchanged): `vkwfc_vertex_input.{h,cpp}` ports
RenderDk::CalcularEntrada and the vertex-format switch to a Vulkan-facing
`WfcVkVertexInput`: per VS element, locate the fetch instruction in patched microcode, extract
fetch slot/stride/offset, map the guest vertex format to a VkFormat (including SINT/SINT_PACK32
and float-as-uint cases; 10_11_11 sets specialization bit 0), keep per-location remap code and
stream binding list. Not yet connected to a pipeline/draw; no caller yet. Compiled into the v116
build. No v116 zip refresh (unreachable code only).

Round 14: `vkwfc_shader_modules.{h,cpp}` adds `WfcVkShaderModuleCache`: lazy
vkCreateShaderModule per relocated `EntradaShader*`, retained until Shutdown (destroyed before the
ShaderPack and layouts). Owned/initialized by VulkanWfcRenderer; compiled and linked in the v116
new-backend build. No pipeline yet; still unreachable from Dibujar.

Round 15: `vkwfc_pipeline.{h,cpp}` adds `WfcVkPipelineCache` / `WfcVkPipelineDesc`.
Creates dynamic-rendering VkGraphicsPipelines from WfcVkShaderModuleCache (VS/PS, PS SpecId0),
WfcVkVertexInput (binding/attribute arrays), topology/restart, color+depth formats, depth test/
write/compare, depth bias, cull/front face, single-attachment blend/write mask. Viewport+scissor
are dynamic states. Pipelines are cached by the full descriptor; shutdown before modules. Owned by
VulkanWfcRenderer and initialized at startup. Compiled+linked. No caller from Dibujar yet.

Round 16: `vkwfc_renderer_dibujar.cpp` replaces the Dibujar stub with a first live-state probe
(NOT a draw yet): on the first recognized draw it maps VGT_DRAW_INITIATOR to a Vulkan topology,
calls BuildWfcVkVertexInput with p.vs/patched microcode, reads RB_COLOR_INFO/RB_DEPTHCONTROL for
formats/depth test/write, fills WfcVkPipelineDesc and calls WfcVkPipelineCache::GetOrCreate;
logs "Dibujar: first live pipeline OK" or the exact failure. Only one attempt per process; it
then returns false and records no vkCmdDraw (vertex/index data, UBO/shared constants, textures/
samplers, descriptor sets and target binding still missing). This build is still v116 flags
(backend ON) in out/switch-vulkan; the published v116 zip was not refreshed.

Round 17: `vkwfc_buffer.{h,cpp}` adds persistent mapped host-visible coherent VkBuffers
(vertex/index/UBO usage selectable). `vkwfc_descriptor_pool.{h,cpp}` adds a 64-set descriptor
pool sized for 12 sampled images + 12 samplers per set, 1 UBO, 3 dynamic UBOs; Allocate(layout) and
Reset. Both are owned/initialized by VulkanWfcRenderer (pool after layouts). Compiled+linked.
Still no vkCmdDraw / descriptor writes.

Round 18 / v117: first actual vkCmdDraw bring-up. `vkwfc_renderer_dibujar.cpp` now (for the first
eligible color draw only) decodes indexes/DMA + vertex fetch ranges, uploads swapped vertices and
32-bit indices into host-visible VkBuffers, ports ComputeViewport from RenderDk, copies real
0x4000/0x4400 constant blocks to 4KB UBOs, fills the 512B shared block (remaps/vmin/ndc/z/alpha/
gamma/bias), allocates all 5 descriptor sets (sampled images/samplers currently one valid 1x1
white dummy), transitions target layouts, begins dynamic rendering, binds pipeline/descriptors/
vertex/index buffers, calls vkCmdDraw/vkCmdDrawIndexed and submits/waits. Only one draw is
attempted per process; no real textures, blend/cull/stencil/OCP/MSAA, etc. Packaged v117
(T3DOTM_wfc_method_117_vulkan_wfc.zip, README_wfc_method_117_vulkan_wfc_draw.md). Not playable,
not hardware-confirmed.

Round 19 / v118: removed the one-shot gate in VulkanWfcRenderer::Dibujar. Every eligible color
draw now uses the real draw path (still synchronous begin/submit/wait per draw); descriptor pool
is Reset before allocating the five sets for each draw (safe because the previous draw's fence
was waited). Logs first real draw only once. State coverage is still the v117 bring-up subset
(dummy 1x1 texture/sampler for all 12 slots; no blend/cull/stencil/MSAA/texture cache/batching).
Packaged T3DOTM_wfc_method_118_vulkan_wfc.zip, README_wfc_method_118_vulkan_wfc_draw.md. This is
expected to be visually very wrong and slower than old path; not a performance result.

Round 20 / v119: fixed the live draw state translation: depth test bit is RB_DEPTHCONTROL bit1,
depth write = bit1+bit2, compare bits4..6; added cull mode/front face mapping; added RB_BLENDCONTROL0
+ RB_COLOR_MASK blend translation (direct-copy detection, factors, ops, write mask for color0);
primitiveRestart enable now follows the guest sc_mode bit21 and strip/fan topologies. Still no
stencil/blend constants/multiple RT/depth bias; textures are still all dummy 1x1 white.
Packaged T3DOTM_wfc_method_119_vulkan_wfc.zip + README_wfc_method_119_vulkan_wfc_draw.md.

Round 21 / v120: fixed the dynamic-rendering attachment mismatch for D24S8: pStencilAttachment
was null while the pipeline had stencilAttachmentFormat set. Now points to the depth attachment
(stencil test/ops still disabled). Added a log every 120 live draws. Packaged
T3DOTM_wfc_method_120_vulkan_wfc.zip + README_wfc_method_120_vulkan_wfc_draw.md.
Still no real textures, no stencil/blend-constant/multi-RT, and sync submit per draw; no hardware
logs returned for v116-v119 in the workspace so none of this is hardware-verified yet.

Round 22 / v121: added full VkStencilOpState fields to WfcVkPipelineDesc/pipeline creation
(front/back fail/pass/depthFail/compare/masks/reference, enabled by stencil_test) and translated
RB_DEPTHCONTROL stencil bits + RB_STENCILREFMASK/_BF in Dibujar. Added
VK_DYNAMIC_STATE_BLEND_CONSTANTS and vkCmdSetBlendConstants(RB_BLEND_RED/GREEN/BLUE/ALPHA).
Packaged T3DOTM_wfc_method_121_vulkan_wfc.zip. Textures remain dummy; still sync submit per draw.

Round 23 / v122: ported RenderDk polygon-offset depth bias translation (PA_SU_POLY_OFFSET
FRONT/BACK scale/offset, sc_mode enable, 24-bit depth multiplier, slope/16) into
WfcVkPipelineDesc.depth_bias_enable/constant/slope. Packaged
T3DOTM_wfc_method_122_vulkan_wfc.zip. No real textures/batching yet; no hardware logs.

Round 24 / v123 -- v122 hardware log received:
- Renderer initialized OK (106VS+145PS), 114960 live draws recorded over ~106s, first swap presented=true, no crash.
- 2534 `Dibujar: guest primitive 8 not supported yet`; one occurs before the first front-buffer resolve+swap.
  RectangleList (primitive 8) was the missing path causing the black screen. `juego 0.0 fps` is
  because Presentar lacked RexSwitchPerfCount(0); fixed.
- Added vkwfc_rectangle.{h,cpp}: ExpandRectangleShader wrapper SPIR-V cache, expanded vertex input
  (stride*3, new locations) and rectangle data expansion (6 host vertices/rectangle, stream records
  q*18+v*3+c, byte order kept). Dibujar now handles primitive 8 indexed/non-indexed and switches to
  wrapper VS before pipeline/draw. Packaged v123 + README_wfc_method_123_vulkan_wfc_rectangle.md.
- Still dummy 1x1 white textures/samplers; sync submit per draw; other state gaps.

Round 25 / v124: no v123 logs yet. Added Presentar success counters: first guest-output blit
log (source WxH/VkFormat/swap base) and every 120 blits. Package
T3DOTM_wfc_method_124_vulkan_wfc.zip. RectangleList/fps-marker fixes from v123 are included.

Round 26 / v125 -- v123 hardware log received:
- RectangleList accepted (first real draw = primitive 8, 6 vertices, VS n1 1E6883FCCDE1F688);
  85,200 live draws in 62.8s; fps counter now works: juego 2.1 fps, CPU 159%, GPU Commands 28.5%.
- v125 frame batching: WfcVkCommandRecorder batch mode (Begin reuses open cmd; SubmitAndWait
  defers; new Flush ends/submits/waits), Presentar flushes pending frame + resets descriptor pool
  + releases frame resources before presentation; per-draw VkBuffers/images/samplers retained in
  g_frame_draw_resources until flush; descriptor pool 64 -> 6000 sets (1200 draws x 5).
  Package v125 + README_wfc_method_125_vulkan_wfc_batch.md. Real textures still dummy.

Round 27 / v126: no v124/v125 logs yet. Added first-three-Presentar resolved-image readback
diagnostic (RGBA8 only): logs center/top-left/bottom-right RGBA to distinguish a black draw from
presentation failure. Includes all v125 batching/6000-set pool changes. Package
T3DOTM_wfc_method_126_vulkan_wfc.zip + README_wfc_method_126_vulkan_wfc_readback.md.

Round 28 / v127: fixed missing WFC PS/shared state: wrote per-sampler inv size
shared[90 + reg*2..1] from the sampler's fetch-constant size bits and set PS specialty bit9
(kSpecInvTamanoTex) and bit15 (kSpecPcfBarato), matching deko defaults. v125 batching and v126
first-frame readback diagnostics remain. Package v127 + README_wfc_method_127_vulkan_wfc_shared.md.
No v125-v126 logs yet; still no real textures.

Round 29 / v128: wrote shared[126] loop word from SHADER_CONSTANT_LOOP_00+31 (same as deko).
Includes v123 RectangleList, v124 Presentar counters, v125 frame batching, v126 first-3-frame
RGBA readback diagnostics, v127 inv-size shared words + PS spec bits. Package v128 +
README_wfc_method_128_vulkan_wfc_loop.md. No logs since v123; 2.1 fps remains latest measurement,
still no real textures and target >10/60 fps not reached.

Round after v128 logs (new goal):
- v128 log: renderer ready; batching got Presentar to 30.0 fps (first 10 s), then 20.6 fps;
  first three Presentar readbacks all RGBA 0 (black); MMU fault at ~00:42:30.996 after 480 blits
  (~12,720 draws, menu transition) -> VK_ERROR_DEVICE_LOST and repeated flush failures.
- Root cause of black: ComputeViewport read viewport enable bits from PA_SU_VTX_CNTL instead of
  PA_CL_VTE_CNTL, so viewport fell back to a 2x2 offscreen region. Fixed.
- v129: chunked batching (Flush+Reset+Release every 64 draws), descriptor pool 6000 -> 1024,
  readback diagnostic on frames 1-3 and every 120th; viewport register fixed. README_wfc_method_129_vulkan_wfc_viewport.md.
  v128 logs copied to history_logs/v128_logs.

Next goal round 1 / v130: no v129 logs yet. Added diagnostic logs to v129 behavior: first-draw
viewport/scissor values and 64-draw batch flush progress. Package
T3DOTM_wfc_method_130_vulkan_wfc.zip + README_wfc_method_130_vulkan_wfc_diag.md.

Next goal round 2 / v131: no v129/v130 logs yet. Added readback full-frame nonblack pixel count
and max RGB to the v130 diagnostics; behavior otherwise identical. Package v131 +
README_wfc_method_131_vulkan_wfc_diag.md.

v131 logs received and copied to history_logs/v131_logs:
- First draw viewport correct 0,0 640x720; no mmu fault/device lost for 46s (42,807 draws).
- fps 29.9 (first 10s), 28.1 (next 10s), then 9.3, 9.3 under heavy post-28s scene.
- Readback format string had only 2 {} per pixel for 4 args -> fields shifted. Decoded real
  values: early frames 0; from 01:08:12 BR R=255; from 01:08:28.720 all sampled channels 255
  (likely white screen from dummy textures), staying 255 to 46.7s.
- v132: fixed readback format (RGBA each, then nonblack X/Y + max RGB). Made dummy image,
  sampler and globals UBO persistent (g_persistent_draw) removing per-draw dummy clear +
  ALL_COMMANDS layout barrier + allocations; 64-draw chunking / 1024 pool unchanged.
  Package v132 + README_wfc_method_132_vulkan_wfc_dummy.md.

Next goal round 4 / v133: no v132 logs yet. Implemented first real 2D texture cache
(vkwfc_texture_cache.{h,cpp}): untiles tiled/linear 2D base levels, endian swap, formats R8/RG8/
RGBA8/2_10_10_10/BC1-5/R16/RG16/RGBA16 + 16F/32F, per-fetch swizzled VkImageView, staging upload
into current batch command buffer (UNDEFINED->TRANSFER_DST->copy->SHADER_READ_ONLY).
Dibujar now binds per-sampler real view for registro<12 when available, else dummy. No mips,
no dynamic refresh, no sampler filter decode, no cubemap/3D/resolved sampling. Includes v132
persistent dummy + corrected RGBA readback format. Package v133 +
README_wfc_method_133_vulkan_wfc_textures.md.

Next goal round 5 / v134: no v132/v133 logs. Added real decoded VkSampler cache
(GetSamplerForFetch) matching RenderDk::SamplerDe: mag/min/mip filters, 8-way wrap mapping,
lodClampMin/Max, borderColor; per-sampler slots now bind real texture+sampler when available.
Unsupported still dummy. Package v134 + README_wfc_method_134_vulkan_wfc_samplers.md.

v134 logs received (copied to history_logs/v134_logs) with user visual report:
- 18 real textures uploaded (6 R8 loading 1280x720/640x360; later DXT1 2048x1024 etc); no textura warnings.
  fps 29.8/28.7/26.6 then 5.0; menu-phase readback nonblack 349/921600 max RGB66.
- User: first loading animation too large/cropped bottom-right; later animations loop first two frames;
  menu still black. v135 adds per-frame guest texture hash + version replacement (old version retired
  until Presentar flush/wait: RecycleRetired/AdvanceFrame); log textura actualizada.
  v136 adds: exp_bias resolve no longer skipped (copy without 2^bias; it happened at 01:31:00.466 before
  menu) and sampler slots now use resolved_->Find(fetch_base) images when written (log sampler usa resuelta).
  Package v136 + README_wfc_method_136_vulkan_wfc_dynamic.md. Still no >10 fps; first-animation crop
  not specifically fixed yet.

Next goal round 7 / v137: no v136 logs yet. Same v136 behavior plus nonblack bounding-box in
Presentar readback (bbox x0..x1, y0..y1) to quantify the oversized/cropped first loading animation.
Package v137 + README_wfc_method_137_vulkan_wfc_bbox.md.

Next goal round 8 / v138: no v136/v137 logs. Added WfcVkResolveCopy:
glslang-compiled tiny fullscreen copy vertex/fragment SPIR-V, combined image sampler+UBO layout,
32-byte host UBO offset+scale, dynamic-rendering pipeline keyed by destination format. Used for
exp_bias != 0 color resolves after flushing prior frame commands and waiting, so the single
UBO/descriptor set is safe; scale = 2^exp_bias. Normal resolves unchanged. Retains v135-137.
Package v138 + README_wfc_method_138_vulkan_wfc_expscale.md. Still unverified on hardware.

v138 logs received/frozen after v138:
- No mmu fault, no crash file; log stops at 02:06:13.185 (16,560 draws) with no error, after 600
  presents (34.14ms/frame) and full-screen nonblack image; user says second animation froze halfway
  and screen is mirrored both horizontally and vertically.
- First loading bbox is full width x0..1279, bottom strip y559..719 (161 rows); resolved samplers
  now used (1040x592 etc. from 02:06:07). v138 perfil NvMap news 55.3/s ~71.5MB/s (two 1280x720
  R8 textures recreated every frame).
- v139: fixed Vulkan NDC convention: clipped viewport now top-left positive abs extents and
  signed ndc_scale = sign(scale) (old Vulkan GetHostViewportInfo), no_clip y sign/offset un-negated;
  replaces deko3d Y-up convention that mirrored all passes. Dynamic texture changes now update in
  place (reuse VkImage/staging, memcpy+transition+copy; once per frame before any use) instead of
  allocating new image/staging/view each frame. Added pre-call log exp_bias scaled copy begin.
  Package v139 + README_wfc_method_139_vulkan_wfc_flip.md.

v139 logs received (saved history_logs/v139_logs):
- Ran ~69s (02:18:04 to 02:19:13), fps blocks 29.6, 22.5, 4.0, 11.3, 11.9, 13.7, 5.9.
- Dynamic texture in-place reupload works; perfil NvMap news dropped from 55.3/s to ~1-4MB/s.
- exp_bias scaled copies are NOT rare: 3C2 and 1E1 (1040x592, scale 0.125) happen twice per frame.
- 02:19:13.235 mmu fault (nvkmd channel 2 lost, error info [0xf82,0x1e,0xdc0e0000,0x2]) during
  second exp_bias scaled copy; VkResult -4 then everything fails; descriptor allocation failures
  are downstream of device-lost, not the initiating cause. 161 scaled copies before loss.
- Last readback 02:19:08 nonblack 2100/921600 max RGB154 bbox x134..1110 y598..719.

v140: merge scaled resolve into the batched command buffer. New WfcVkResolveCopy::Record with
push constants (32B: ivec2 offset, ivec2 source_size, float scale, pad[3]), descriptor set
allocated from main descriptor pool via descriptor_set_layout(); no per-copy Flush/Wait/reset.
Clamped texelFetch coords to source extent in recompiled fragment shader. Success log
exp_bias scaled copy record ... (batched) first64; color resolve (exp_bias...) first16.
Package v140 + README_wfc_method_140_vulkan_wfc_batchcopy.md. Unverified.

User confirmed v139 image mirror (left/right + up/down) is fixed.
v140 had a bug: its batched scaled copy allocated a COMBINED_IMAGE_SAMPLER descriptor set from
the main pool, but WfcVkDescriptorPool had no COMBINED_IMAGE_SAMPLER budget. v140 zip/README/
package removed. v141 adds the 5th pool size (COMBINED_IMAGE_SAMPLER, max_sets=1024).
Package v141 + README_wfc_method_141_vulkan_wfc_batchcopy.md. Unverified.

User feedback on v139: mirror fixed; menu option text is visible but the menu has NO background;
entering the game picture crashes (v139 log's exp_bias-scaled-copy MMU fault at ~69s).
Correction: readback nonblack includes alpha; center was (1,0,1,255), so "nonblack 921600" was
not proof the menu background rendered. The text UI takes a different path.

v142 root-cause candidates from comparing deko RenderDk::PrepararTextura (texturas.cpp:438-453):
- resolved textures in deko use VistaDe(*resuelta, swizzle, rb_swap?BGRA:RGBA); v136-141 used
  raw rt->image.view (identity), no fetch swizzle / no rb_swap host channel mapping.
- deko overrides ancho_out/alto_out with resolved image dimensions; our FillSharedConstants
  used fetch[2] size for per-sampler shared 1/size words. Now takes resolved cache and overwrites
  width/height for written resolved fetches.
v142 adds WfcVkResolvedTexture.views cache keyed (guest_swizzle,rb_swap), GetSwizzledView using
MakeSwizzle+host BGRA/RGBA, logs swizzle/view status, uses it in Dibujar. Keeps v141 batching.
Package v142 + README_wfc_method_142_vulkan_wfc_resolved_swizzle.md. Unverified.

v142 logs received; user: menu background STILL not visible (text is visible).
- All resolved samplers report swizzle 688 (identity): v142 swizzle change is a no-op for these.
- Batched exp_bias scaled copies run (64 record logs due to cap, 0 failed, 16 color resolve exp).
- fps blocks (10s each): 29.6,28.4,29.6,29.4,29.5,21.9,4.3,4.3,4.3,4.1,15.8,14.7.
- Still MMU fault at 02:51:12.940 (~131s, 226,440 draws) during a batch flush; info address
  0xddcd0000. v139 fault was ~69s/105,720 draws; batching only delayed it. Descriptor alloc failures
  again downstream.
- Menu Presentar readbacks: center mostly 4,4,4,0 with max up to254; final swap image dark.
v143: diagnostic only. Every120 Presentar, full readback of all written RGBA16F resolved textures
(190A0000 1040x592,1888C000 520x296,18F40000 264x148,18C66000 132x74 etc), log center,
top-left, max|v|, nonzero count via xenos_half_to_float. Resolved sampler log now also has
original fetch WxH. Purpose: distinguish dark resolved targets from resolved-sampling/composite bug.
Archive v142 logs to history_logs/v142_logs. Package v143 + README_wfc_method_143_vulkan_wfc_hdrdiag.md.

v143 logs received (history_logs/v143_logs):
- resolved diag over 5 samples: 190A0000 1040x592 is EXACTLY all zero (max|v|0, nonzero0/2462720).
  1888C000 520x296 has center alpha1/RGB0 max1 nonzero153400/615680; 18F40000 & 18C66000 all zero.
  fetch sizes: 1040x592 matches; 264x148 real vs fetch260x148 for 18F4/18C66 (v142 override active).
  swizzle remains 0x688. fps blocks 29.7,25.2,4.2,5.4,17.0,19.3,9.7; MMU fault still at
  07:02:10.224 (info 0xdbf80000), plus 1862 downstream descriptor alloc failures.
- Root cause direction found: deko RenderDk v95 missing 1E1g3 scene-resolve injection
  (dibujos.cpp:1703): after bright 1E1g12 resolves to temp, guest sometimes doesn't resolve
  1E1g3 (the exact 3C2 scene copy) into same temp before 3D5f2; 3D5f2 samples bright 1E1g12 ->
  white wedge. deko triggers on color target base1E1 fmt12 resolve; clears on 1E1 fmt3 resolve
  same base; injects DestinoColor(0x1E1,3,1040) -> resolved temp 1040x592 scale1 just before
  3D5f2 (C0 base3D5 fmt2) in same frame. Reference frame3480 has that log and 190B0000 becomes
  nonzero 122->192/192.
v144 ports this injection with WfcVkResolveCopy::Record (batched), adds frame_index_ and
ultima-resuelta fields, armed/injected logs. Keeps v143 diagnostics. Cleanup #10 retains
v142+v144 (rollback NROs archived), removes v141/v143 artifacts but archives v143 logs.
Package v144 + README_wfc_method_144_vulkan_wfc_scene_resolve.md. Unverified.

v144 logs received (history_logs/v144_logs); user: menu background still not visible.
- scene-resolve state armed 4 times (frames 1111,1242,1243,1252) but NO injected missing log
  and no injected failure/warning: the Dibujar guard never matched.
- resolved diag 190A0000 after arm still v111/v120 all zeros (nonzero0). fps blocks:
  29.6,27.8,24.7,4.1,14.6,17.4,11.7; MMU fault at 08:55:50.948 info 0xdc070000, still ~76s run.
v145 diagnostics: log disarm by1E1g3, log scene-wait saw3D5f<fmt> draw(frame,armed), log state still
armed at Presentar before ++frame, and every120 Presentar read back HDR render targets base
0x3C2/0x1E1/0x3D5 (center/max|v|/nonzero, target diag). Goal: learn whether guest resolves
1E1g3 (clears armed) or no3D5 draw occurs, and whether 3C2/1E1g3 source targets have content.
Package v145 + README_wfc_method_145_vulkan_wfc_scene_diag.md. Unverified.

v145 logs received (history_logs/v145_logs):
- armed 4 times (frames 818,1041,1042,1051), disarmed by 1E1g3 4 times same frames.
  scene-wait saw 3D5f2 draws 16 times all frame818 armed0. No injection needed: guest DOES
  resolve1E1g3. still-armed0. So v144 missing-injection workaround does not apply.
- target diag: 1E1g12 1040x1040 nonzero~312465/4326400 max131008 center0; 1E1g3 1040x1040 all0,
  1E1g3 560x720 all0; 3C2g3 1040x1040 all0; 3C2g3 520x720 only alpha1 nonzero307320. So scene
  target3C2g3 empty -> guest1E1g3 resolve writes0 to190A0000 ->3D5f2 samples0.
- key: 30 warnings `guest primitive 13 not supported yet` at 09:41:04.548..10.625, first 0.45s
  before MMU fault09:41:04.995. At09:41:04.937 color clear base3C2 then4 primitive13 warnings
  then fault. No primitive13 before scene phase. deko supports primitive13 as DkPrimitive_Quads.
  Likely the rejected QuadList scene/background draws are why3C2 remains empty.
- v145 fps 29.7/23.6/3.4/14.3/16.4/17.0; last Presentar1080. Deko ref also3C2=0 at f1080 first
  nonzero f1800 (f1680 30 draws to3C2 still0). Our run only reached~1100.
v147: add QuadList->TriangleList conversion (indexed and nonindexed, pattern v0,v1,v2,v0,v2,v3,
  topology TRIANGLE_LIST, no restart, count/4 floor); plus v146 3C2 diagnostic counters/logs:
  `3C2 draw entry`, `3C2g3 draw state`, `3C2 draw stats: entries N recorded M`; warning includes
  C0 base/format. v146 intermediate artifact deleted. Package v147 +
  README_wfc_method_147_vulkan_wfc_quadlist.md. Unverified.

v147 logs received (history_logs/v147_logs):
- primitive13 warnings gone (30->0). 3C2 draw stats (all base0x3C2): 0,0,0,98,98,98,2375,14255,
  17918,18398,18398,18398,19350; entries==recorded. So 3C2 draws now recorded.
- BUT target diag 3C2g3 1040x1040 still all0 (10 samples through 10:06:04), 1E1g3 still0,
  resolved190A still0 v371. 3C2g3 520x720 alpha1 only nonzero307320.
- First12 3C2 draw states all viewport 520x720 (not 1040): entry1 prim8 rect count3 source2
  maskF sc00010000 dc00008777 vs1E6883FCCDE1F688 psA4A965C189287B99; then 11 prim1 point count1
  mask0 scissor16x16 dc0 vsB6C9863F710683EC psA4A965C189287B99. Stats19350 not split by pitch.
- v147 fps 29.5,26.5,22.4,3.9,4.3,4.3,3.8,10.6,14.9,24.9,15.8; run ~118s to Presentar1560 then
  MMU fault10:06:04.644 info0xdb700000, 959 batch flush failed cascade. readback at1440 center
  134,186,242,255 max255 full; 1560 dark center0 nonblack2097 max154 bbox text.
v148 diagnostic only: split 3C2 counters by pitch1040+fmt3: debug_3c2_1040_entries_/recorded_;
  print `3C2 draw stats: entries N recorded M | 1040g3 entries N recorded M` every120;
  first16 1040g3 draw entry and state logs (state now includes blend, cc); non-1040 only first12
  `3C2 other draw entry: pitch fmt ...`. QuadList conversion kept. Package v148 +
  README_wfc_method_148_vulkan_wfc_3c2split.md. Unverified.

v148 logs received (history_logs/v148_logs); user: menu background still missing, game crashes when
entering first-level in-engine cutscene.
- v148 1040g3 entries did grow: 73 then 2515,4883,5338,6691 all recorded; total3C2 8441.
  BUT first16 1040g3 entries all mask0 (RB_COLOR_MASK&0xF==0): first state vp1040x592 scissor1040x592
  mask0 sc00019802 dc00700776 blend00010001 cc87000007 vs6D769D8D32187155 ps9F511130CF709453;
  next15 are pointlist count1 scissor16x16 mask0 vp1040x1040. So those are depth/occlusion
  prepasses; v148 did not count whether later 6675 entries have nonzero mask.
- target diag3C2g3 1040 still allzero;1E1g3 zero;resolved190A v144 zero.
- run10:11:14->10:12:47 93s, last Presentar1560, fps29.5,26.4,24.5,24.0,11.3,3.7,16.2,12.9,5.9.
  MMU fault10:12:47.265 info0xdd290000 after116640 draws; 959 flush failed cascade; 7
  PM4_DRAW_INDX_2 Failed in backend after device-lost are cascade. no untranslated warnings.
- FOUND CODE BUG (v149 fixes): indexed path computes vmin/vmax, copies vertex streams starting at
  guest address+vmin*stride (buffer holds vmin..vmax) but uploads absolute indices v. With vmin!=0
  indices shifted; values >vmax-vmin+1 read past the VkBuffer => likely MMU fault/wrong geometry.
  v149 subtracts vmin from all non-restart decoded indices, except RectangleList (handles own base)
  and non-indexed quads (already local). QuadList indexed expansion also subtracts vmin.
- v149 diagnostics: separate debug_3c2_1040_color_entries_/recorded_ (mask!=0) + first16
  MASKED entry / COLOR state / COLOR range (vmin vmax vertices index_count indexed quad) logs;
  stats adds `| 1040 COLOR entries N recorded M | prim13 N recorded M`; prim13 entry first16.
Cleanup #11 at v149: keep nodes v147/v149 (rollback NROs), delete v145/v148 artifacts; logs kept.
Package v149 + README_wfc_method_149_vulkan_wfc_indexbase.md. Unverified.

v149 logs received (history_logs/v149_logs); user: still no menu background, in-engine cutscene crashes.
- key correction: Presentar target diag3C2=0 was taken AFTER exp_bias resolve then color clear3C2.
  v149 shows sequence color clear3C2 -> COLOR draws -> exp_bias copy3C2->190A -> resolve ->
  color clear3C2 -> Presentar. So previous "3C2 empty" conclusion was invalid (clear-after state).
- 1040 COLOR (mask!=0) entries exist: 38 then420 then1554 of4693 1040g3; first16 all maskF prim4
  count6 source0(kDMA, indexed) range vmin0 vmax3 vertices4 index_count6; vp-0.2,0.2 1040x592
  sc00018002 dc00700766 blend00010001 cc87000007 vs020374833BE4210C ps996362802F036BBA.
  Same shader hashes as deko f1080 trace; deko D3C2g3 also0 at f1080 and f1680, first nonzero f1800.
- v149 fps29.6,26.3,24.6,3.4,14.3,17.5,24.8,21.4,9.4; ~94.5s to Presentar1680; MMU fault
  10:50:01.671 info0xdb710000. index-vmin fix did not change symptoms; COLOR ranges vmin0 (fix still correct).
- prim13 appears at end10:50:01.226 (0.45s before fault): 16 entries count12/16 source2(kAutoIndex)
  ps/vs yes C0=1E1f12 pitch1040 maskF. NOT 3C2! So earlier QuadList→3C2 assumption was wrong;
  QuadList draws to1E1g12. They may be cutscene trigger; also vertex fetch clamp possible OOB.
v150 diagnostics only: (1) in Copiar before color clear3C2 after COLOR recorded: Flush pending
  (wait), readback 3C2 via staging BEFORE clear, log `3C2 preclear diag frame ... center ... max|v| ...
  nonzero ...` first + every120; reset pool/release and begun=false after; (2) flush before and after each
  prim13: `prim13 pre-flush ok/failed`; post record flush `batch: flushed N draws [prim13 isolate]`;
  (3) `prim13 range: vmin/vmax/vertices/index_count/indexed/quad/source`;
  (4) warn `vertex stream clamped: requested/start/available` when start+needed>available (stride0 too).
  Package v150 + README_wfc_method_150_vulkan_wfc_preclear.md. Unverified.

No v150 logs by round40. Proactively built v151 (same diagnostics plus a real clamp fix):
- v150 added preclear3C2 readback before clear, prim13 pre/post flush isolation, prim13 range,
  vertex clamp warnings.
- v151 fixes vertex fetch truncation: old code shrunk VkBuffer when start+requested>available
  but still drew original index range -> OOB vertex read possible. Now requested = vertices*stride
  (or span stride0), buffer allocated for full requested (<=64MB), zero-filled, then copy only
  available needed bytes. Clamp warning remains. RectList unchanged. Index-vmin, QuadList etc kept.
Package v151 + README_wfc_method_151_vulkan_wfc_clampfix.md. v150 package still in root (ignore).

v151 logs received (history_logs/v151_logs); user still no background and cutscene crash.
- run11:07:11->11:08:38.226 ~87s, last Presentar1320; fps29.6,26.3,24.7,3.1,3.9,16.4,16.9,14.4;
  MMU addr0xdb720000. Addresses suddenly match deko reference (190B0000,1889C000,18C76000,18F5...);
  resolved diag190B0000 v146 allzero. target diag after clear expected0.
- `3C2 preclear diag` only at frames839,840 (both allzero, recorded1/2). The `%120==0` gate stopped
  firing after840 for unknown reason; so later clear-pre values still missing. v152 switches to
  relative-frame interval last+120.
- clamp warnings 8: all stride0, requested16>available4 on target1E1f12 prim4 and target3C2f3 prim4.
  v151 zero-padding applied but crash persists -> clamp not the only cause. no regular-stride clamps.
- prim13 isolation: 16 entries/ranges, first4 recorded+flushed individually SUCCESS
  (vmin0 vmax11 vertices12 index_count18 indexed1 quad1 source2); 4 `batch flushed1 [prim13 isolate]`
  then a normal batch64 (live115352) succeeded. ~10ms later NEXT submit failed MMU (first core error
  `Dibujar: batch flush failed`). So prim13 itself is not the direct trigger; a following ordinary
  cutscene draw batch is.
v152: after first prim13 set static isolate_after_quadlist=true and flush EVERY subsequent draw
  individually; on failure error log now includes exact draw context (target fmt/prim/count/index_count/
  vmin/vmax/indexed/vs/ps/pending). Success logs limited. Also preclear cadence fixed relative.
  Package v152 + README_wfc_method_152_vulkan_wfc_drawisolate.md. Unverified.

v152 logs received (history_logs/v152_logs): user says game flow now reachable but scene all black,
menu background still missing. LOGS: MMU fault0, batch flush failed0, no errors; run11:38:21-11:43:04
>4m43s last Presentar2280, 388200+ live draws; 1138 prim13 isolate all success. So per-draw flush
avoids device lost (but fps collapses 24->0.5-4 after first prim13).
- 3C2 preclear diag FULL 5 samples: frame1734 recorded1 max0; 1985 rec440 0; 2117 rec2004 0;
  2237 rec18342 0; 2357 rec64298 0. Last stats entries62941/62941,1040g3 57266/57266,
  1040 COLOR40695/40695,prim13 742/742. So 40k maskF colour draws actually executed yet 3C2 before
  resolve is strictly zero. Not 'not reached' nor mask0. resolved190A allzero.
- ROOT candidate found in deko PrepararDestino destinos.cpp:742: the game NEVER issues a depth clear
  via RB_COPY_CONTROL; depth test GreaterEqual with reversed Z range1..0; a new depth target
  cleared1 rejects every fragment, so deko clears EVERY NEW render target to COLOR0,0,0,0 or
  DEPTH0.0/stencil0 at creation. Our WfcVkTargetCache::GetOrCreate created VkImage but never
  initialized it (layout UNDEFINED/content undefined), explaining maskF draws producing zero.
v153 fix in vkwfc_render_targets.cpp after CreateWfcVkImage: local WfcVkCommandRecorder (batch=false)
 Begin, WfcVkCmdClearColorRect(zeros full pitch x height) or WfcVkCmdClearDepthStencilRect(depth0,
 stencil0 full), SubmitAndWait, Shutdown; destroy image & return null on failure; log
 `target init clear color/depth base ... pitch ... WxH`. Once per new target. Keeps all v152
  isolation/preclear etc. Package v153 + README_wfc_method_153_vulkan_wfc_targetinit.md. Unverified.

v153 logs received (history_logs/v153_logs), user still reports scene black/menu bg absent:
37 target init clear succeeded (incl depth base000f1 pitch1040), no MMU/error, last Presentar2160.
3C2 preclear diag only3 samples: frame1575 rec1 zero; 1835 rec453 zero; 2138 rec831 zero.
=> init clear necessary but not sufficient.
USER HINT: check how old Vulkan solved menu -> inspected backups_v99_sdk_vulkan Vulkan path and util/draw.cpp:
old GetHostViewportInfo z_min=saturate(offset_z), z_max=saturate(offset_z+scale_z) allow reverse-Z;
normalized_depth_control same enum; our ComputeViewport+shared[123]/[127] already mirror it. Old maps
D24FS8 to D32_SFLOAT_S8+optional pixel float24; WFC uses D24_UNORM like deko v97 (which works).
REAL BUG FOUND: logs v152 at11:40:17.142-17.181 and v153 at11:54:27.307-.333 have 8x
`[vkwfc] textura: cache llena (256) - se usa dummy`. Texture cache v133 placeholder hard-stops at256
entries and returns nullptr forever; caller binds 1x1 dummy. No eviction. Hits right when scene loads
many textures; explains UI text fine but all scene/background textures dummy=>black though draws run.
Deko RenderDk::SoltarTexturasSiHaceFalta (texturas.cpp:867) has512MB budget and releases unused120frames.
v155 texture cache: replace hard stop with LRU. Entry.bytes=data.size(); track texture_bytes_=256MiB
budget (staging+image ~2x); max4096. EvictLeastRecentlyUsed: only entries checked_frame!=frame_
(current frame descriptors/draws still pending); pick oldest checked_frame, move unique_ptr to retired_,
subtract bytes, erase; new texture then uploaded normally. RecycleRetired now actually destroys host
buffer+image and clears (called in Presentar only after Flush+wait); Shutdown cleans retired too.
Log LRU evict N (first8/every256); all4096 active in same frame -> dummy warning (unlikely).
Also v155 includes v154 diagnostics: at Presentar every120 read all depth targets width>=1000 and log
`depth diag base ...f.. WxH: depth0 N depthNonzero N min .. max .. stencilNonzero N / N`; in Dibujar
log each new 1040g3 maskF VS/PS pair (first64) `3C2g3 1040 COLOR shader change N ...`; first16 3C2
COLOR log depth info/zrange/attached. Package v155 (T3DOTM_wfc_method_155_vulkan_wfc.zip, NRO SHA
7738191D6B2BC9FFD3A00B2A1E87B70B52158E1A5A44A715B96546AA472CA43D, zip SHA
67FCD02E35C5EBB6E8782E8922477517C03E808167E07EE604C57CD87AEBBBD0) + README_wfc_method_155_vulkan_wfc_texevict.md.

v155 logs received (history_logs/v155_logs): user says menu bg still black, scene black no characters,
HUD only text no graphics. No MMU/errors; log8386 lines last Presentar3600 (~1055.92ms/frame).
LRU evict=0, cache llena=0 -> 4096/256MiB cache no longer hard-stops. REAL PROGRESS: target diag
1E1g12 1040x1040 becomes NONZERO at12:18:19 (max.3513 nz1676086, later max65536 nz1013418), previously
allzero in v153. But 3C2g3 1040 and resolved190A0000 still allzero; final nonblack687->27022/921600.
3C2 preclear 6 samples allzero: frame1523 rec1;1793 rec452;3276 rec830;3396 rec12472;3516 rec32692;
3636 rec74485. NEW depth diag: 1040 target base000f1 ALWAYS all zero (depth0 1081600 depthNonzero0)
across44 samples;1280x1280 only2 nonzero points. So NONE of the 60237 3C2 COLOR / 82575 1040g3 draws
write depth -> fragments do not survive rasterization/depth/vertex stage; not merely colour/sampling.
Shader-change log shows actual scene shaders: change9 vs1BD243D3DAD7534A ps3D3D870F8A5EAD87 prim4
count417 source0 = deko v97 f1800 first3C2 main scene draw; change32 020.../662369...; change39
5EA8.../57FA...; up to change64. Last stats entries90225/90225,1040g3 82575/82575,COLOR60237/60237,
prim131125/1125. First16 COLOR state same deko: vp -0.2,0.2 1040x592 sc1040x592 maskF sc00018002
dc00700766 blend00010001 cc87000007; zrange1..0 info00010000 attached1 pitch1040 height1040 ->
viewport/scissor/depthkey/z range all match deko.
FOUND missing translation: WFC vkwfc_vertex_input.cpp NormalFormat ignored 'entero' flag (d1 bit13).
Deko AtributoDe uses Sscaled/Uscaled when !entrada_entera && entero; WFC always Snorm/Unorm. Scaled
integer vertex positions become0..1 instead of0..65535 => collapsed/misplaced geometry => no fragments
write depth/colour. UI rectangle/text path unaffected by regular vertex fetch. FIX v156 NormalFormat
now takes entero: format6 ->R8G8B8A8 SSCALED/USCALED; format7 ->A2B10G10R10 SSCALED/USCALED_PACK32;
format25 ->R16G16 SSCALED/USCALED; format26 ->R16G16B16A16 SSCALED/USCALED; int inputs still SINT/UINT;
normal UNORM/SNORM unchanged. Also SCENE detail log for VS1BD2... first3 draws: prim count source vmin
vmax vertices index_count indexed clip vte sc dc vp z scissor cull front dt dw dcmp colfmt depfmt
attrs bindings, each attr loc binding offset format, each binding fetch_slot stride. Keeps all prior fixes.
Package v156 + README_wfc_method_156_vulkan_wfc_vertexformat.md (zip45,599,241B; NRO115,437,168B;
NRO SHA94F7D62542D54DEDBCA2F38C61E65D368304A6FC2E218627A65D15F1A368EF64; zip SHA
B7F30BDAD8006B4C97301AB6ACE088F991B2AB23F621EB39B45FA3B8092B8E5C). Unverified.

v156 logs received (history_logs/v156_logs): USER SAYS MENU BACKGROUND RESTORED, HUD GRAPHICS APPEAR,
but characters/scene absent; HUD ammo/health numbers do not decrease on use. v156 logs no MMU/errors;
LRU evict0 cachellena0. Presentar readback full nonblack921600 at menu frames (center24,48,74 etc)
vs earlier687~27022 -> entero/SSCALED fix really restored menu bg. target1E1g12 nonzero max.029 nz975014.
BUT main 3C2 still allzero: preclear 5 samples frame709 rec1,947 rec424,1092 rec802,1212 rec12338,
1332 rec32593 allzero; target3C2/1E1g3 0; depth1040 13 samples all zero (1280 depth nz60077 other pass).
last stats entries40288/40288,1040g3 35738/35738,1040 COLOR22452/22452,prim13 623.
SCENE detail VS1BD243..: prim4 count417 source0 vmin0 vmax97 vertices98 index_count417 indexed1
clip00080000 vte0000043F sc00018002 dc00700766 vp -0.25,.25 1040x592 z1..0 sc1040x592 cull2 front0
dt1 dw1 dcmp6 colfmt97 depfmt129 attrs12 bindings3. attr0 fmt106 R32G32B32_SFLOAT binding0; attr4
fmt37 R8G8B8A8_UNORM binding1; attr5/6 fmt39 R8G8B8A8_USCALED binding2 (v156 fix active!); attr7/8/11
fmt83 R16G16_SFLOAT binding2. bindings fetchslots95 stride12,93 stride4,94 stride20. Matches deko f1800.
So entero fix worked but main3C2 still has no fragment writing depth. HUD numeric update separately
undiagnosed.
v157 diagnostic: after SCENE logs, before pipeline create, for color_info base3C2 fmt3 pitch1040 (all
mask incl depth-only) set desc.cull_mode=VK_CULL_MODE_NONE; log
`v157 CULL DIAG draw N: 3C2g3 1040 cull X -> NONE (front F sc ...)`. Goal isolate winding/cull: if
preclear/depth become nonzero -> front-face handling wrong. Also SCENE detail now logs first6 uploaded
uint32 indices, indices32/dma_size/endian/vmin_offset, and first uploaded POSITION xyz float from
binding0. Keep all. Package v157 T3DOTM_wfc_method_157_vulkan_wfc.zip 45,601,088B; NRO115,441,264B;
NRO SHA52317B8B8D47C653A3CB6961382B41CA7C03D8A4EFA33FB25F26A49380411617; zip SHA
765BF3B0A1D5AB47BA7533B1D9E1E142AE543351E1EAFCDCF9D12927E6107738; README_wfc_method_157_vulkan_wfc_culldiag.md.

v157 logs received (history_logs/v157_logs), with user's all-black 1280x720 screenshot and hint "looks
like scene/characters are written off-screen". CULL DIAG x4 (draw1 cull2->NONE sc00019802;2-4 cull0);
no MMU/errors; preclear 5 samples frame1348 rec1,1587 rec428,1762 rec806,1882 rec14811,2002 rec34789
allzero; depth1040 13 samples allzero; stats28551/28551,1040g3 25601/25601,COLOR16987/16987,prim13391.
last present center0 nonblack1280/921600. => culling/winding NOT cause; restored normal cull in v158.
SCENE detail1 indices: 44 45 46 54 53 56 (indices32=0 dma_size400001A1 endian1=k8in16 vmin_offset0)
=> plausible indices. first position: -1214.319946,779.872986,111.225998 finite plausible world coords.
=> vertex/index data fine; issue is projection/clip-space (or Vulkan stage after).
Offline spirv-cross VS1BD2 shows: g_UboVertex_v[6..9] then v[0..3] swizzled matrix math -> S359;
clip.w=S359.z; clip.z=S359.w*shared123+S359.z*shared127; clip.xy=S359.xy*shared70/71+shared72/73*w
(+shared66/67 half); globals g_ManualesR0==0xFFFFFFFF zeros gl_Position (we set2); remap position shared74.
v158 removed cull override; added CPU reproduction inside first3 SCENE detail blocks using EXACT uploaded
uniform_slots float4[0..9], shared[] and uploaded vertex positions: full VS1BD2 swizzle math per all
vertices of first draw (98) -> log `SCENE detail N clip stats: inside K w_nonpos W xy_out X z_out Z / vertices`,
`clip0: x y z w`, `shared: ndc ... half ... zscale ... zoffset ... remap_pos ...`, `ubo v0..3` and `ubo v6..9`
actual floats. If clip outside -> inspect matrix/shared; if inside but depth0 -> Vulkan raster stage.
Package v158 T3DOTM_wfc_method_158_vulkan_wfc.zip 45,603,513B; NRO115,449,456B; NRO SHA
4EA5B331EAC63D869A03674A40595037701F056768CF7A4C0E4D72403DB53546; zip SHA
0F688EF95A43E007C4D7FC3A95A9F7D9B65724EF597CE48E410AEAA70AA64409; README_wfc_method_158_vulkan_wfc_clipdiag.md.

User extended goal max rounds to999 and sent v158 logs (history_logs/v158_logs); still black, no errors.
v158: preclear4 samples frame637 rec1,851 rec401,1026 rec779,1146 rec13656->check exact13566 allzero; depth1040 allzero; stats27699/27699,1040g3 25049/25049,COLOR17311/17311,prim13423; last present center0 nonblack1280.
PROBLEM: v158 CPU clip math skipped: `CPU clip math skipped: non-identity position remap E88`.
Decoded remap 0xE88 lanes [0,1,2,7]: SPIR-V starts out=input then code<4 selects raw[code], code4->0,
code5->1, code6/7 leaves raw; yields (x,y,z,w), then HLSL sets result.w=1 -> semantically identity.
GPU used this remap too; not render bug, only diagnostic check ==0xFFF wrong. v159 fixes CPU helper to
execute generic remap exactly then same VS1BD2 swizzle math and prints clip stats/clip0/shared/ubo.
No GPU render change in v159. Package v159 (45,603,479B, NRO115,449,456B; NRO SHA
6D9C7B02CDAAC5C38057E2E6C5AC60EE8F0881E9C2D2316E2D1223A03DA810D8; zip SHA
D5C9AF8E0616D02369AC4D98BBA93887A2C054BD5F317A65BF8103ADDB28C7E7; README_wfc_method_159_vulkan_wfc_clipremap.md).

v159 logs received (history_logs/v159_logs), still black, no MMU/error. CPU clip ran:
SCENE detail1 clip0 x133586.5 y14235.35 z-64383.6 w-64459.41; stats inside0 w_nonpos98 xy_out0 z_out0 /98.
detail2 inside0 w_nonpos575 /575. detail3 inside0 w_nonpos38 xy_out41 z_out56 /98. shared ndc1,-1,0,0
half .000962,-.001689 zscale1 zoffset0 remapE88. ubo v0[-1.28211,0,.17909,.17927],v1[.23363,0,.98282,.98380],
v2[0,2.31685,0,0],v3[0,0,-99.9,0];v6[40.72872,12.35492,0,0],v7[-12.35492,40.72872,0,0],v8[0,0,42.5614,0],
v9[-53343.36,-61736.49,-10831.22,1]. S334 = transformed world pos (-112436,-44976,-6097,1); using actual
matrix math first vertex S359=(133648,-14126.5,-64403.9,-64439.5) => clip.w=S359.z -64404 <0.
First two draws all w_nonpos; third 38 w<=0, others xy/z clipped; inside0. So likely geometry offscreen.
Caveat: first3 might be naturally culled objects; need more draws and ensure GPU uses same UBO.
TYP0 in CPU diagnostic: v159 used .xzyw instead of actual HLSL line283 .xzwy for second nested term.
v160 fixes CPU swizzle to (0,2,3,1) (w stays negative for first vertex); expands SCENE detail from first3
to first64 1BD2 main-scene draws (clip stats/clip0/shared/ubo/indices/position/attrs each). No render change.
Package v160 45,603,482B; NRO115,449,456B; NRO SHA FF706BC39F999294EDF5503CD24274E138D3DBA4AF9568452B2C3F5B1A67A805;
zip SHA37AD96E51F21BE4B597D14FF9A3963C39726154B35203885BCA0C5E3D5BCE350;
README_wfc_method_160_vulkan_wfc_clipstats64.md.

v160 logs received (history_logs/v160_logs): CRITICAL CORRECTION. After fixing outer swizzle to xzwy,
64 VS1BD2 clip stats: detail1 inside0 w_nonpos98; detail2 0/575; detail3 inside19 w_nonpos38 xy_out41;
detail4 xy_out575; detail7 inside292; detail8 inside193; detail9 inside396/396 with clip0 x3130.47
y-9966.74 z20460.76 w20581.24 => ndc(.151,-.483,.994). 42 of64 are inside396 and xy_out0; z_out always0.
all64 sc00018002 dc00700766. preclear frame2498 recorded40200 allzero; 1040 depth allzero; stats entries
63512/63512,1040g3 57862/57862,1040COLOR41364/41364,prim13820. No errors. So v159 'all offscreen' was
CPU swizzle typo artifact. Many main-scene vertices ARE inside clip volume; problem occurs after vertex
stage (GPU depth/raster/pixel or GPU input descriptor mismatch).
v161 diagnostic: for 3C2g3 1040 draws (all mask) after desc.depth_compare computed6 set
desc.depth_compare=VK_COMPARE_OP_ALWAYS (keep depth test/write, target, viewport zrange, shader).
log first4 `v161 DEPTHCMP DIAG draw N: 3C2g3 1040 compare 6 -> ALWAYS (test1 write1 dc00700766)`.
If depth/preclear become nonzero/color appears -> comparison rejection; if zero -> comparison not cause.
SCENE detail diag added: biasEnable,biasConst,biasSlope,globalsManual,depthTest,depthWrite,depthCompare.
Kept fixed CPU swizzle/64 draw stats. Package v161 (45,604,515B,NRO115,449,456B,NRO SHA
6057F13C2EA5CB0D5EAE83A0A761EBDD1C46EB6EE85F7DBA62CA09962FD64AEA; zip SHA
F3AB8DE1A82FE0BA4F7396FEC584BA004BF934FDED2964912FA868AB2784856E; README_wfc_method_161_vulkan_wfc_depthcmpdiag.md).

v161 logs received (history_logs/v161_logs), user says chars/scene still black. BUT depth compare ALWAYS
unlocked intermediate rendering: 3C2 preclear first nonzero frame1576 center.0477,.0726,.0821 max.3215
nz1845264/4326400; frames1696,2006,2278,2398 nonzero (last nz1771000 max207.625 recorded40174). resolved
190A nonzero nz1751687 max30.84; target1E1g12 nonzero1032978; 1E1g3 nonzero1793049 max246.75. No errors;
stats entries78302,1040g3 68602,COLOR40278,prim13718. But Presentar final RGBA8 1280x720 source still black
(nonblack1280, bottom line), matching user. v161 DEPTHCMP: draw1 compare7->ALWAYS test1 write1 dc776; draw2-4
dc0 test0 write0. SCENE diag bias0,globalsManual2,test1,write1,compare7(print after override). Depth diag
at Presentar still0 because end-frame depth clear in copiar.cpp521-536 (z0; deko log), so Presentar reads
cleared depth, not proof no writes. v162 diagnostic: extend ALWAYS to ALL draws with depth_test enabled
(was only3C2g3 1040), log first8 `v162 DEPTHCMP DIAG draw N: target {:03X}g{} pitch {} compare {} -> ALWAYS
(test write dc depthFmt)`. If final image appears, whole chain was blocked by GEQUAL; then inspect actual
pre-clear depth values/direction and implement proper semantics (ALWAYS only diagnostic). If still black
with intermediates nonzero, inspect downstream final pass input/format/blend. Render logic otherwise same.
Package v162 45,605,103B; NRO115,453,552B; NRO SHA
74D5B7045DC37412E3A3632563F3E507EC4A44A0E7200C18A3CCACC649F9DBF0; zip SHA
1DF307FA51E5A905DEF0045E2FBCCB0F97F9D57AE2F71D1CBB7611F0C0C030A8;
README_wfc_method_162_vulkan_wfc_globaldepthcmp.md.

User asks to start FPS optimization in parallel (menu too laggy). v161 per-120-frame log ms/frame:
before prim13 33.8-33.9ms; after scene start N1680=248ms,N1800=295ms,N1920=66.5,N2040=83.6,
N2160=60.1,N2280=357,N2400=737.6ms(1.36fps). Source: v152 isolate_after_quadlist set true at first
prim13 made every draw call Flush (real SubmitAndWait: vkEnd+queueSubmit+createFence+wait+destroy).
Batch_mode is on but isolate forced real flush each draw. v163 performance experiment: remove
isolate_after_quadlist, prim13 itself still isolated; normal batch size kDrawBatchSize=8 (was64 in
v151 which MMU-faulted after scene transition,1 in v152 safe). Every8 draws submit/wait then reset pool
and release frame resources. Log first24 normal batches. Includes v162 global depth ALWAYS experiment
and fixed CPU clip diagnostics. v162 standalone delivered but no logs yet. If v163 stable expect large
drop from per-draw wait; if MMU again try4/2 or investigate lifetime. Candidate package163
T3DOTM_wfc_method_163_vulkan_wfc.zip 45,605,172B; NRO115,453,552B; NRO SHA
F6874533203C4CC70FB9D5D9162A8D03A580AEEE9323B56802B27EAB862B7BEC; zip SHA
2696CFAE9CE3075087DEFBA3A75A4FFF79EE9D6DF27AFABFE6B5282113A0A347;
README_wfc_method_163_vulkan_wfc_batch8_fps.md.

v162 logs received (history_logs/v162_logs), user only gave logs. No MMU/error. Global depth ALWAYS:
3C2 preclear nonzero from frame644; resolved190A nz~1.75-1.84M; 1E1g12 final center6.8359,6.8398,6.6172
max42.6562 nz1847040;1E1g3 max144.375 nz1669924. Presentar readback15 samples: #4-8 startup center1,0,1
nz920320; #9-10 menu background center24,48,71 full nz921600; #11-13 transition center12,11,12 etc full;
#14 at14:42:41 gameplay becomes center0 top-left0 bottom-right16,28,41 nonblack1280/921600 bbox y719 only;
#15 nonblack1281 bbox y718..719. So menu/transitions still show but gameplay still black despite nonzero HDR
intermediates. depth1280 max now000001 vs v161 01AF00 (global ALWAYS affected). v164 diagnostic: only
1280x1280 color target is 2D0g0 (init clear); present source resolved1F5F8000 RGBA8 1280x720 from resolve
target pitch1280x1280. Add Dibujar logging for every draw to base2D0 pitch1280 (first24 then every512):
`v164 FINAL2D0 draw N (frame F): fmt G pitch1280 mask M prim P count C src S vs HASH ps HASH dc SC`;
Presentar every120 frames reads final target2D0g0 RGBA8 and logs `v164 FINAL target 2D0g0 1280x1280 v#:
center... top-left... nonzeroPixels N/1638400 max RGB`; readback line now preceded by `v164 Presentar source
base XXXX v# (front_base XXXX)`. v164 reverted v163 batch8 in source to proven-safe per-draw isolation so
diagnostics visible; v163 package still exists for separate FPS test and has no logs. Package v164
45,605,978B; NRO115,457,648B; NRO SHA5170EFAF9FD21A166D9A1EEF2E520AB6015C98C5A11997564D9165645EBF7192;
zip SHAF7D1A43001AFD452A3F56C72AEA35DC93D026316E7DCE2EBFF4D570C343004F3;
README_wfc_method_164_vulkan_wfc_finaltargetdiag.md.

User asks whether v164 includes v163 FPS optimization. It did NOT (v164 reverted batch8 for safe
diagnostics). Built v165 = v164 final-target diagnostics + v163 batch8 performance experiment.
Source currently v165: no isolate_after_quadlist, kDrawBatchSize=8, prim13 isolated, first24 normal
batch logs. Package v165 45,605,870B; NRO115,457,648B; NRO SHA
078D612F89A0F99B7834304CDA0DFCFEE76F74571A6687731A1B04DD5C160D76; zip SHA
BEF53314FA282C3F3072558D7D9AD962268EDBE29E27B39F25DCCCAFC993298B;
README_wfc_method_165_vulkan_wfc_batch8_finaltarget.md. v163/v164 still available separately.

v165 logs received (history_logs/v165_logs); user reports previously-solved cutscene/in-engine animation
crash returned. ROOT: v165 reintroduced v163 8-draw batch; confirmed MMU at14:56:43.656 frame~1147,
channel2 lost info=[0xf82,0x1e,0xddb40000,0x2], batch flush failed target1E1f3 prim1 count1 VS B6C9863F710683EC
PS A4A965C189287B99 pending8 => device lost then 1667 descriptor allocation failures. Owned mistake.
v165 diagnostics before crash: Presentar source base1F5F8000 vN front_base1F5F8000 same, version grows v1..1046
=> source selection correct. FINAL target2D0g0 1280x1280: menu full nonzero921600/1638400 center24,52,82 etc;
gameplay last center0 top-left0 nonzeroPixels12570/1638400 maxRGB162, matching Presentar nonblack12570 bbox
y483..719 => final target itself has only12570 pixels; final composite draws do not put scene into 2D0g0.
FINAL2D0 draw logs ~80896 by frame1150 (~70/frame). Sampled majority mask0 prim1 count1 src2 VS B6C986...
PS A4A965... dc00000000 sc00010000 (no color/depth/stencil output; backend no occlusion query). Real
maskF draws prim4 counts30/108/1152/1494 etc and one prim6 count4 VS7156CE.. PSF6AF.. dc00700730.
v165 FPS before crash: 43.06,34.66,34.71,44.60,42.07 ms/frame pre-scene; after:720 blits126.2ms,840=98.31,
960=87.11,1080=67.50 (14.8fps) then MMU at~1147. Batch helps but unsafe.
v166 HOTFIX: revert8-draw batch entirely to v152 per-draw isolation (isolate_after_quadlist true, prim13
isolated); add early skip of provable no-op point draws: primitive1 && count1 && (RB_COLOR_MASK&0xF)==0 &&
(RB_DEPTHCONTROL&0x3)==0 -> return true before resource alloc, log `v166 SKIP no-op point draw N (frame F):
target..pitch..vs..ps..dc..mask..` first4 then every20000. ~70/frame mostly this type; skipping saves empty
submissions without batch risk. All other draws still per-draw safe. Keep v164 FINAL target diagnostics,
v162 global ALWAYS, v156 entero,v155 LRU,v153 init. Package v166 45,606,513B; NRO115,457,648B; NRO SHA
28EFBC3CF51AA492BD15B8B904AED74AB96B245306AD7DD14F620147C8455515; zip SHA
DC3751F07F9F6895E0C834CF48B03DFA45909476E17794EE26AF71F16EB78D9E;
README_wfc_method_166_vulkan_wfc_hotfix_nobatch_skippoint.md.

v165 extra analysis: FINAL2D0 sampled maskF real draws through frame952 (last sampled71168); later
sampled only mask0 point no-ops through crash1147. Sparse every512 sampling may miss real draws, so
not conclusive that final composite stops. Also target diag only read RGBA16F; 3D5g2 target
(guest fmt2 = A2B10G10R10_UNORM_PACK32; deko probe D3D5g2 had 128/192 sampled nonzero at frames480/600/720)
was never read in our logs! scene-wait saw3D5f2 draws atframe869. This is likely final post-processed
scene target. v167 = v166 safe hotfix + diagnostics: (1) every120 frames read3D5g2 1040x1040 packed word,
log `v167 target diag 3D5g2 1040x1040 vkfmt {} v#: center raw HEX top-left raw HEX / nonzeroRGB N/1081600
max10bit M`; (2) FINAL2D0 logging changed from first24+every512 to first24+every128 real draws (v166
skips noops before counter, so counter only real colored draws) to resolve sampling ambiguity.
Package v167 45,607,451B; NRO115,457,648B; NRO SHA
C61886FEE6E092C94A01C70CABEB6A696C0B6035617A711716616D3D4A8E1F73; zip SHA
127893B479E9A6A7F01FF3A0DE18758D1E02F219B725DD549F2E0AC0F80A9834;
README_wfc_method_167_vulkan_wfc_3d5diag.md. v166 no logs yet.

v167 logs received (history_logs/v167_logs); user says v167 broke all previously fixed. It MMU-faulted
at startup:15:25:12.958 channel2 lost info=[0xf82,0x1e,0xf7560000,0x2], Presentar submit failed
VkResult-4, RefreshGuestOutput failed, then467 errors; only862 log lines, no v167 3D5diag output. Before
crash only new behavior was v166 skip hit 4 times at frame0: target000f0 pitch0 VS B6C986.. PS A4A965..
dc0 mask0. These are pre-init pitch0 draws that in v156-v165 were processed normally then returned false
at pitch==0 (logged Vulkan WFC rejected first shader draw). v166/v167 early skip returned true; after target
init/texture creation GPU MMU. So skip hypothesis WRONG. Those apparent no-ops must not be skipped.
v168: DELETE entire skip no-op point draw block. Return rendering to v162 safe per-draw baseline plus
v164 diagnostics and v167 3D5g2 readback + every128 FINAL2D0 log. No batch8, no skip, no optimization.
Package168 45,606,163B; NRO115,457,648B; NRO SHA
604CA437AAE1946C3649B28FE6B9F8E6FE71B9F94D2DFC1B3904C8F3BF99BB21; zip SHA
A36AA6069665B7E58A07A7D13063E68F617A8F2DE1859681095FE77F540AB792;
README_wfc_method_168_vulkan_wfc_revert_skip.md. v162 known-stable package remains fallback.

v168 logs received (history_logs/v168_logs): stable, 9734 lines, mmu/channel lost/batch flush/error all0.
FPS pre 42.92/34.70/34.70/45.45/42.58ms; scene N720=114.78,N840=70.52,N960=71.29,N1080=43.39,N1200=68.85,
N1320=441.40,N1440=779.73,N1560=1320.01ms (no acceleration). Presentar last 12539→1280→2461→44697
nonblack/921600 max255 bbox full at22:02:44 (~4.8% only), noerror.
Packed3D5g2 1040x1040 diag (vkfmt64): menu 21:56:49 nonzeroRGB614640 max10bit16;21:57:08/16 raw05213443
nz614640 max156. At21:57:25 transition becomes ZERO while1E1g3 max8496 nz655169; stays zero through later
gameplay (22:00:05,22:02:44 only1040 pixels max6) while1E1g12 nonzero1844037 etc and1E1g3 nonzero1710821.
CRITICAL: at21:57:41 gameplay transition log creates NEW packed targets: 1E1g2 pitch1040 1040x1040 and
3D5g2 pitch520 520x720 (plus 3D5g2 1040 old). v168 only read old3D5g2 1040 => cannot conclude postprocess
failed; active chain may be1E1g2→3D5g2 520. v169= v168 safe baseline + diagnostics only: (a) read ALL packed
1E1g2 and3D5g2 any size, log `v169 target diag {:03X}g2 WxH vkfmt64 v#: center raw top-left raw /
nonzeroRGB N/count max10bit M`; (b) every120 frames summary `v169 color-draw counts (maskF) frames A..B:
base=count...` for all draws with color mask; (c) trace all3D5g2 draws any pitch first24 + every128:
`v169 3D5g2 draw N (frame F): pitch P mask X prim Q count C src S vs HASH ps HASH dc SC sc SC`. No GPU
render changes, no batch8/no skip. Package169 45,611,303B; NRO115,465,840B; NRO SHA
8B10B29F6A442C16D223B0985B1D9BBDCC06786109CA31945117156EA884FBB2; zip SHA
3AB5392CFA0FDD9BBD5B6880E41765702E0055CF03B95586B276C8A15525B185;
README_wfc_method_169_vulkan_wfc_packed_targets.md.

v169 logs received (history_logs/v169_logs), user reports a very thin strip of image at bottom edge of
screen, suspects offscreen rendering. Stable:12024 lines,1.818MB, mmu/channel lost/batch flush/errors all0.
New color-draw summary by base decimal: frames0..1680 only720(0x2D0)=~235/120; frames1680..1800 huge
720=27127,481(0x1E1)=462,962(0x3C2)=154,981(0x3D5)=77,1114(0x45A)=770,0=77;1800..1920 720=42146,
481=720,962=240,981=120,1114=1200,0=120;1920..2040 720=38186,481=618,962=206,981=103,1114=1030,0=103;
2040..2160 only720=9183;2160..2280 0=1,481=5,720=4747,962=383,981=1,1114=14;2280..2400 0=3,481=15,720=409,
962=1137,981=3,1114=42. So true scene phase began frame1680 and 3D5g2 1040 was nonzero during1680..2040
(05413842 max153 /05514045 max154 /05413C45 max149,nz614640), went zero at22:14:58-22:15:07 after 3D5
draw counts dropped. v168 had only reached~1560 so missed scene phase. At22:15:09-10 new targets created:
1E1g2 1040x1040 and3D5g2 520x720. Frame2466 first real new draw: pitch520 maskF prim8 count3 src2
VS1E6883FCCDE1F688 PSA4A965C189287B99 dc00008777 sc00010000. Frames2492/2508 pitch1040 maskF prim4
count54/90 src0 VS7041887C89FD6AF6 PS377032352B0F9ACA dc00700762 sc00018000. Log ended frame2519; next
target diag at2520 missed by120 cadence => no readback of bottom-strip phase. v169 3D5g2 draw logs first24+
every128 (10624 count at2519, mostly no-op point1 mask0 dc0; sampled distinct states as above).
v170 = same stable GPU path + diagnostics: cadence target_diag/Presentar readback/color-draw summary from
120 to15 frames (hits2475/2490/2505/2520); add bbox to FINAL target2D0 and packed target diag
(`v170 FINAL target 2D0g0 ... bbox x.. y..`, `v170 target diag {1E1,3D5}g2 WxH ... bbox`); 3D5g2 draw log
every32 (was128). No GPU logic changes. Package170 45,611,229B; NRO115,465,840B; NRO SHA
588D3D611E0396F3296F08C45A4F6F66815BC4DF1304152E1031DF125171EDB3; zip SHA
E15485DCDE225175F799834C69D03E912760357140C865F2477752F16AFF0357;
README_wfc_method_170_vulkan_wfc_gameplayphase_diag15.md.

v170 logs received (history_logs/v170_logs) + real photo from user showing basically dark screen with a
very thin bright line at bottom edge. Stable: mmu/channel lost/batch flush/errors0. v170 heavy15-frame
readbacks slowed: FPS480=100ms,600=162,720=151,840=104,960=104,1080=126,1200=621,1320=1109.8ms.
Timeline: at22:29:19.885 new targets1E1g2 1040x1040 and3D5g2 520x720 created. 3D5g2 520 and1E1g2 stayed
ZERO entire rest of run. 3D5g2 1040 before transition had menu content (nz614640 bbox x0..1039 y0..590
max16); after transition 22:29:25 zero;22:30:02 nz11 bbox x100..110 y591..591 max10bit16;22:31:15 nz39
x0..239 y591;22:31:40..22:33:54 stable nz456/1081600 max10bit17 bbox x0..907 y591..591. ALL nonzero pixels
strictly row y591 = last row of1040x592 viewport -> precisely the bottom line in photo. Upstream HDR still
full:3C2 preclear frame1126 nz1780017 max124, frame1246 nz1675005 max138;1E1g3/1E1g12 nonzero~1.2-1.8M
through22:33:53. Multiple shaders colour-write3D5g2 after transition: VS7041887C89FD6AF6/PS377032352B0F9ACA
(prim4 count72/90/54 etc maskF dc00700762), VS91EEC5FA665F89DA/PS EFD0F9A0A37C7C7B (prim4 count6 mask7),
VSCFBB8C5BE06BF270/PSAEB0BE70A57AEE15 (count36/60 maskF). So not overall offscreen. Final2D0 after transition:
22:29:25 nz1280 bbox y719 only; then nz1599 bbox y717..719;22:33:08 nz41113 maxRGB255 bbox full x0..1279
y0..719;22:33:54 nz43857 (~2.7%) max255 bbox full. Leftover could be loading screen progress line/UI or
broken postprocess output.
v171 diagnostics only, same stable GPU path no batch8/skip: after ComputeViewport in Dibujar log for
base3D5 fmt2 draws first24+every64:
`v171 3D5 state N (frame F): pitch P prim Q count C mask X vp x,y WxH z min..max scis WxH+ox,oy
ndc x,y clip R vte R win R tl R br R`. (If scissor is only1row or offset591 -> our scissor/offset bug;
if vp full and scissor full -> shader/NDC/depth or game loading UI; if vte/clip changed -> transform.)
Restore heavy readback cadence15->120 while keeping bbox/packed diag/v170 color counts and 3D5 draw log
every32 so run faster/progresses longer. Package171 45,612,429B; NRO115,465,840B; NRO SHA
95162C5607C7C88AFA2B384EBAF14D1DB4895E2DB73B16A09E3BDE01B2C696B0; zip SHA
0810583E4303E9C3322D0745C227B634CC5554414DE8590DCCF4503FC7D39931;
README_wfc_method_171_vulkan_wfc_3d5viewportdiag.md.

v172: referred ONLY to local Switch ports repos/XMOW-nx (deko3d) and repos/deadpool-nx (Renut Switch).
XMOW UE3 internal res uses FSystemSettings ScreenPercentage (targets stay1280x720; view rectangle shrinks,
engine upscales; HUD720) - not directly transferable to WFC target-size path. Deadpool Renut
app/src/renut_engine/gpu/render/draw.cpp ComputeViewport lines~2698-2935 explicitly classifies
`screen_space=(vte&0x0F)!=0x0F || !(xs>0)||!(ys<0)` (D3DRS_VIEWPORTENABLE false: vertices are pixels);
host viewport then covers whole target and shader maps pixels to clip via screen_scale/screen_offset.
Our WFC ComputeViewport only checked PA_CL_CLIP_CNTL bit16; if gameplay VTE lower4 bits are disabled but
clip bit not set, our code fell back scale=1,offset=0 -> tiny2x2 viewport and pixel-coordinate vertices
clipped to an edge, exactly matching 3D5g2 only row591 while upstream HDR full. v172 adopts only the
missing partial-VTE rule: `WfcIsScreenSpaceViewport(r) = (VTE&0x0F)!=0x0F || (CLIP_CNTL>>16)&1`;
when true ComputeViewport uses full color-target viewport + NDC remap (existing no_clip branch), and
FillSharedConstants uses zscale1/zoffset0 for same condition. Logs first24:
`v172 screen-space viewport draw N: target 3gP pitch .. prim .. count .. vte .. clip .. -> vp .. scis ..`.
v171 3D5 state logs and120-frame readbacks kept. No batch8/skip. Candidate not hardware tested:
package172 45,613,836B; NRO115,465,840B; NRO SHA
80487A2B475BD704080FB7B9B07AF01BD17E5D072F14B3DD5297F0B79846BC1D; zip SHA
A34A3D3C64C99B9E4481D4EEA5FD331FE41BACE88808CF749F05B32C2DDC964F;
README_wfc_method_172_vulkan_wfc_screenspace_viewport.md.

v173: v172 logs disproved viewport hypothesis: every color-writing3D5g2 draw has vp0,0 1040x592,
scis1040x592+0,0, ndc1,-1, clip00080000, vte0000043F. v172 screen-space change only hit mask0 no-op
draws and was reverted in v173. User clarified there is NO loading progress bar; black screen is already
first-level real-time cutscene. v172 runtime: at00:17:49 new phase, final2D0 only1280 pixels y719;
00:19:04 3D5g2 row591 nz9 x100..108;00:21:24 row591 nz1040 x0..1039 (full width), final2D0 45970 px
bbox full. No MMU/error.
ROOT (strong): final3D5 pass is VS91EEC5FA665F89DA / PS EFD0F9A0A37C7C7B (mask7 prim4 count6).
Decompiled tmp_psefd0.hlsl: S0/S2/S3 are Texture2D, S1 is Texture3D<float4>; output color is essentially
S1.Sample(...) * PS constant / exp bias. deko working log frame1680/1800 postps: S1=32x32f6e0 (UE3 color
grading 3D LUT, guest fmt6). Our vkwfc_texture_cache.cpp GetOrCreateView line200 rejected ALL dimensions
!=k2DOrStacked, so S1 got 1x1 dummy -> final composite zero except boundary row. Project already had
vkwfc_final_draw_test.cpp lines294-302 noting EFD0 S1 is Texture3D and 2D view mismatches/MMU; runtime
cache simply never supported it.
v173 implements 3D texture upload: accept DataDimension::k3D; 3D dims width=(fetch2&0x7FF)+1,
height=((fetch2>>11)&0x7FF)+1, depth=((fetch2>>22)&0x3FF)+1; fmt6 RGBA8, uncompressed only;
port deko RenderDk::LeerVolumen (texturas.cpp:380-410) linear slice stride
((pitch_blocks+31)&~31)*bytes*((blocks_y+31)&~31), tiled via DesplazamientoMosaico3D; byte order/hash;
WfcVkImageDesc image_type/view_type3D, extent z=depth; swizzled view3D; VkBufferImageCopy.extent z=depth;
Entry.depth tracked; first16 log `vkwfc v173 textura 3D base WxHxD formato6 ... VK_IMAGE_TYPE_3D /
VK_IMAGE_VIEW_TYPE_3D`. v171 3D5 state logs +120frame bbox diag retained; no batch8/skip; v172
screen-space behavior reverted. Package173 45,615,672B; NRO115,469,936B; NRO SHA
E5371425E8B0FC9D5020D3F0EBDCAE8794EC13E8F148EDD45C49DFD4BA95BD52; zip SHA
193A3824CA9833133D60337A0B5866399A673D331F7EE9B504F4695509ACCE42;
README_wfc_method_173_vulkan_wfc_texture3d_lut.md. NOT YET DEVICE TESTED.

v173 device result: startup to full black/no sound. Log only11107B/105lines, ends at "Vulkan WFC renderer
ready" with no vkwfc error/MMU; regression from v173 3D change (v172 booted and reached first-level cutscene).
Cause: GetOrCreateView returned VK_IMAGE_VIEW_TYPE_3D for every fetch dimension==k3D without checking the
shader sampler's declared type. Deko RenderDk::PrepararTextura texturas.cpp:424-434 guards
TipoVolumen(tipo_shader)!=volumen -> empty; D3DXPARAMETER_TYPE Texture3D=8/Sampler3D=13. Our SamplerShader
has `tipo`. Startup likely had a 3D-dimension fetch bound to a Texture2D sampler -> NVK dimension mismatch,
silent death (final_draw_test notes reverse mismatch causes NVK MMU).
v174: GetOrCreateView adds shader_type arg; caller passes sampler.tipo; require fetch volume==(tipo8||13)
and fetch cube==(tipo9||14), mismatch returns nullptr to existing dummy; resolved-cache branch skipped for
volume/cube samplers. Added first8 `vkwfc v173 texture/sampler dimension mismatch: fetch dim N shader tipo T
-> dummy`. Real 3D LUT support retained (LeerVolumen, image/view3D, in-place z=depth, log). v172
screen-space behavior remains reverted. No batch8/skip. Package174 45,615,883B; NRO115,469,936B; NRO SHA
9C6F2651E2CD9884CF7203B363333300C22256C7D772476822095D7BAB69D833; zip SHA
4E72B109B5F48C28542BC7A7E92B85A0FA494509819C00374BDE75671868670F;
README_wfc_method_174_vulkan_wfc_texture3d_typematch.md. v173 rejected. v174 NOT YET DEVICE TESTED.

v175: read local first-series Switch port J:\6209e33a1e2f044f985e059d72c07f8d\transformers-nx
(Transformers: The Game, Renut/deko3d, not UE3). Graphics references: app/src/renut_engine/gpu/backend/video.cpp
301-335 creates separate null Texture2D/Texture3D/Cube and per-dimension null slots; textures.cpp357
NullSlot(dimension); textures.cpp handles Texture3D as first-class (HostDimension, depth from fetch, 3D
image/view, ReadLevel z slices; 3D tiled run=1), confirming our v173 LeerVolumen port shape. Lesson for WFC:
v174 type guard alone left default fallback always2D dummy; a Texture3D shader with invalid fetch would
still get a 2D view -> NVK crash. v175 adds PersistentDrawState.dummy3d (1x1x1 VK_IMAGE_TYPE_3D/view3D),
creates/clears/transitions it alongside dummy2d, and in sampler binding if GetOrCreateView null and
wants_volume picks dummy3d.view; 2D samplers still dummy2d. Keeps v174 fetch-dimension-vs-sampler.tipo
validation, real 3D LUT upload, v171 viewport logs+bbox, v172 screen-space revert, no batch8/skip, deko97
untouched. Package175 45,615,760B; NRO115,469,936B; NRO SHA
E652AAF7B513F31AE38FFF5E7D9CBD2D4623FB47A539936D0D4AE559780B7B0E; zip SHA
653550BCFD9724D489C8EB139313FB0E1F1B2CDED5856EF08202BFEAF382B1F8;
README_wfc_method_175_vulkan_wfc_transformersnx_reference_null3d.md. v174 not tested, v175 NOT YET DEVICE TESTED.

v175 DEVICE TESTED (2026-12-20): picture visible, no MMU/error. Log has `v173 textura 3D 16FE0000
32x32x32 formato 6 mosaico -> 131072 bytes VK_IMAGE_TYPE_3D / VK_IMAGE_VIEW_TYPE_3D`, no sampler
dimension mismatch. After it 3D5g2 1040x1040 has nonzeroRGB 614640/1081600, bbox x0..1039 y0..590;
FINAL2D0 full 1280x720 nonblack. User: geometry wrong, some models missing, fps single digits.
v176: removed the leftover v161/v162 diagnostic override that forced every depth compare to ALWAYS
for every draw with depth test (v173 3D LUT was the real black-screen cause, so override unnecessary
and disables hidden-surface removal -> geometry/occlusion errors). Now uses guest depth_compare
(same enum order; scene is GEQUAL6 with reversed-Z). Perf without reviving batch8/skip: reusable
VkFence in WfcVkCommandRecorder; thread-local host-buffer recycler in vkwfc_buffer (draw only, used
only after Flush wait; 2048 buffers/128MB cap); cached physical-device memory properties. Keeps
batch64 before first QuadList and per-draw isolation after, prim13 isolation, pool reset/release
order. Still one depth-resolve copy warning in v175 untouched. Build accident: old out/switch-vulkan
cache got corrupted during reconfigure and cannot incrementally build; v176 clean full Vulkan build
in out/switch-vulkan-v176 (T3DOTM_VULKAN_GRAPHICS=ON, REXGLUE_USE_VULKAN=ON,
REXGLUE_SWITCH_DEKO3D=OFF, WFC_BACKEND=ON, BUILD=176, PYTHON_EXECUTABLE set). A wrongly configured
deko3d build in that dir was discarded; final NRO size equals v175 115,469,936B and no v162
DEPTHCMP string. Package176 zip 46,972,171B; NRO SHA
2CEDB1393114F9EBAB00E43BA827658740A7559BE13109B959B570EEC59D267A; zip SHA
A0FFB1A1F620BABED1C54AB183942B3A0F195BC260F9E43E97C9ED0BB00C0E2E;
README_wfc_method_176_vulkan_wfc_depth_perf.md. v176 NOT YET DEVICE TESTED.

v176 DEVICE TESTED: REGRESSION. Real depth compare without reset = black geometry again
(target diag 1E1g12/1E1g3/3C2g3 all zero, 3D5 only old menu constant), and user reports hang on
exit; log truncates mid-write at 04:28:56, no MMU/flush error recorded. All v176 perf changes
(reusable fence, host-buffer recycler, cached props) REVERTED to v175 baseline: they showed no
convincing fps improvement and are suspect for the exit hang.
v177: root cause of v176 blackness is the missing per-frame depth reset, already in the working
deko reference: repos/rexglue-sdk/src/x360/deko/destinos.cpp:2422-2434 (v75) clears depth target
key base000 fmt1 pitch1040 to 0.0 at end of every frame because the game never sends depth clear
via RB_COPY_CONTROL. WFC only cleared newly created targets. v177 = v175 preserving all stability
plus: (1) depth_compare uses real guest value, v162 override removed; (2) Presentar after the
guest-output blit finds existing depth target (new WfcVkTargetCache::FindDepthTarget, no create),
records full 1040x1040 WfcVkCmdClearDepthStencilRect depth0.0 stencil0 and waits, logs
`v177 end-frame depth-clear N: base 000 fmt 1 pitch 1040 z 0.0`. Files restored from
backups_v176 for commands/buffer/dibujar before applying. Built incrementally in
out/switch-vulkan-v176 (now correct Vulkan config) BUILD=177. NRO 115,469,936B SHA
C713E509C34C4D4FEC757548B46E8426F055585EBF494DB14DE7BEB6CCB5935A; zip 46,972,573B SHA
36A014B13495CFD312830AF7241B67B16BC9B74BE6E72F8BEED097541BCA7356;
README_wfc_method_177_vulkan_wfc_endframe_depthclear.md. v177 NOT YET DEVICE TESTED.

v177 DEVICE TESTED: end-frame clear really ran (logs 1,120,...840), 1040 depth later read zero
(depthNonzero0), but target diag1E1g12/1E1g3/3C2g3 1040 still all zero and3D5 still only old
menu01004010: screen still black. No errors. v178: depth clear was not made visible to the
depth-tested draw: WfcVkCmdTransitionImage returned early when oldLayout==newLayout and
WfcVkCmdClearDepthStencilRect only called it on a layout change, so clear (and one-shot new-target
init clear) -> later draw had no memory dependency in the same attachment layout. v178 removes the
early return only for same-layout DEPTH_STENCIL_ATTACHMENT_OPTIMAL and makes
WfcVkCmdClearDepthStencilRect always call helper; other paths/layouts unchanged. No fuse/buffer
pool restored from v176. Built incrementally BUILD=178. NRO115,469,936B SHA
B136C0AE75FF6BA6A2AA7141C2B83A83A6BBE1EABABF2DD7F9165418B313E9F1; zip46,972,348B SHA
01896080EB9806F8C17FDF0DA45AD0089E75DDA2BA583E8FE7D5DAFBF794D5D8;
README_wfc_method_178_vulkan_wfc_depth_barrier.md. v178 NOT YET DEVICE TESTED.

v178 DEVICE TESTED: picture is back, no MMU/errors. Real depth + end-frame clear + same-layout
depth barriers work. But performance tiny: Presentar windows 1200=68.9ms,1320=84ms,1440..1680=43ms,
1800=68ms,1920=442.44ms(2.26fps),2040=787.07ms(1.27fps); by frame2062 ~2.2s/frame; fps samples
0.4-2.5. Perfil: one CPU render thread99.8%, GPU Commands ~1.5%. Draw count vs color counts:
frames1800..1920 total74760/120=623 draws/frame vs 19882 maskF/120=166 color/frame;
1920..2040 total119040/120=992 vs32211/120=268 maskF. ~724/frame are mask0 point1 no-output
draws (FINAL2D0 sample: prim1 count1 dc0 mask0), each after first prim13 frame1852 hits full
per-draw buffer/pipeline/submit wait -> CPU bottleneck. v179: skip them only AFTER all baseline
validation including nonzero pitch + color target creation (unlike v166/v167 early return true for
the four pitch0 frame0 draws which caused MMU). Condition mask==0 && !stencil_test && !depth_write
(depth_write bits1&2); all color/stencil/depth-writing draws still run. Logs
`v179 skip no-output draw N (frame...` at1 and each10000. No batch8, no v176 fence/buffer pool.
v178 behavior otherwise unchanged. Package179 zip46,972,610B; NRO115,474,032B SHA
02E684DB6AD57FCE20BCF7B4F70D5F1A3F5368180C79F02C72B22C8F8F5EFC4B; zip SHA
3DE6C158FFEF95031AD8AB96CFE9C6F6D9E980017DBA4F4FDD73965D33BC37AA;
README_wfc_method_179_vulkan_wfc_skip_nooutput.md. v179 NOT YET DEVICE TESTED.

v179 DEVICE TESTED: REGRESSION, MMU at frame455 in first scene, xfly info=[0xf82,0x1e,0xf7570000,0x2]
after textures1F4C3000/1F47F000/1F43B000 created, Presentar submit failed, then device lost.
Build179 log shows skip1 at frame1 pitch640 and skip10000 at frame438; no batch:flushed64 before
crash: skipping before QuadList changed batch64 membership/submit points (did not increment
g_pending_draws). v180: save `v180_isolated_before_draw = isolate_after_quadlist` before setting
it for prim13; skip no-output only if that was already true. Before first QuadList, v178 path
byte-for-byte behavior; first prim13 itself not skipped; after isolation every draw independent
so skipping after it doesn't regroup. Same skip condition mask0 && !stencil && !depth_write.
No batch8/fuse/pool. Package180 NRO115,474,032B SHA
E5B6FAAFB75045B00BB85D47F74B2F624167DD82456EA0A9827AB7742611ECEE; zip46,972,357B SHA
BE85C4B98A08517C9625DF1E4E00A278012ABDA70F8CCCDC3F355DD30F9D1293;
README_wfc_method_180_vulkan_wfc_skip_after_isolation.md. v180 NOT YET DEVICE TESTED.

v180 DEVICE TESTED: no MMU/errors; skip from frame1209 after first QuadList reached120000 skips
by frame1456. BUT real-depth path still loses gameplay: frame1320 1E1g12/1E1g3 nonzero (cutscene
visible), frame1440 1E1g3 zero,3C2g3 zero, final only bottom bar alpha0 (scene black). Same zero
1E1g3/final alpha0 already in v178 (no skip) frames1920/2040 -> NOT caused by skip; v177-v180
true depth/clear/barrier path does not correctly render all scenes. v175 behavior (depth ALWAYS)
is the user-confirmed normal-scene baseline. v181 reverts presentar/dibujar to v175 backups and
undoes rt_ops v178 depth barriers (removes end-frame clear, restores early return); retains only
v180-proven post-QuadList skip (renamed v181 log; quadlist-before path identical v175) and adds
host-buffer recycler (32MiB/1024) + thread-local memory props cache. No VkFence reuse (v176
change still reverted). All v173-175 LUT fixes remain. Package181 zip46,974,065B; NRO115,474,032B
SHA540A65F7CB311362FBC4F8C7AEC61E35F1DB76F2C9A9E564716E75DC9E448895; zip SHA
96168E31D83169C46A8813373EFAEAF0A9AA52EEB5E54E844117C27070A7BCA6;
README_wfc_method_181_vulkan_wfc_return_to_v175_plus_safe_perf.md. v181 NOT YET DEVICE TESTED.

v181 DEVICE TESTED: visible all scenes/no MMU; log build181, skip reached120000 at frame1571;
user screenshots show wrong model layering vs Xenia because v181 uses depth ALWAYS. v182 hybrid:
real guest depth on all targets, restore v177 end-frame depth clear + v178 same-layout depth
barrier, keep ALWAYS only for 1E1g3 guest fmt3 pitch1040 composite target that went zero in
v178/v180 gameplay. Keep post-QuadList skip and32MiB buffer recycler. This is an unverified
candidate fix. NRO SHA59613D94B2D0544B060E29C1B20365F1298CB873D8C097AFB981011701594AB3;
zip46,974,355B SHA DD37A6CF73541CED7A68536D2B36C71DB6EF560163AFFE8F1C91AB9B971B91F8.
README_wfc_method_182_vulkan_wfc_hybrid_depth.md. v182 NOT YET DEVICE TESTED.

v182 DEVICE TESTED: FAILED to restore all scenes. Build182 log no MMU but frame ~1320/1440
1E1g3 1040 still nonzero0 and3D5 old01304411/final alpha0: gameplay still missing. So the
per-target ALWAYS exception (1E1g3 fmt3 pitch1040) did not rescue it; failure is not merely that
target's depth compare. Source rolled back to v181's global ALWAYS path (referred v183 in comment,
not built/packaged). Visual occlusion remains unsolved; DO NOT claim fixed. v181 package remains
the only known all-scenes-visible fallback. Correct next investigation needs identify actual
draws/pass that turn 1E1g12 nonzero into 1E1g3 zero, rather than another blanket depth flip.

v188 DEVICE TESTED: same partial picture/layer issue; log 1E1g12 nonzero1.80–1.85M while
1E1g3 zero. New review found partial-depth bug: overrides only `depth_compare=ALWAYS` for
non-owner passes, but leaves `depth_write=true`. For dc00700766, test/write/GEQUAL are enabled;
non-owner draws therefore unconditionally overwrite shared Z. Compare enum direct cast itself is
correct (Xenos GEQUAL=6, Vulkan GEQUAL=6; viewport reverse-Z1..0 valid).

v189 DEVICE TESTED: image visible, layering still wrong. v190 DEVICE TESTED: adding real compare
to 3C2g3 blacked scene. Log evidence frame881: a preceding 1E1g3 depth-writing pass, then
3C2g3 geometry using RB_DEPTH_INFO00010000/base000/fmt1/pitch1040; no depth clear between. The
1E1g3 depth attachment key was not logged in that old run, so shared root was highly likely but
not proven. v190 black run changed multiple depth-writing targets at once.

v192 IMPLEMENTED/BUILT, NOT DEVICE TESTED: designate 1E1g12 and 3C2g3/pitch1040 as scene depth
owners; only these keep guest compare/write. For all other targets, keep color visible with compare
ALWAYS, but force depthWrite=false when guest requested writes. This prevents 1E1g3/composite
passes from corrupting the shared depth used by scene geometry. Log suppressed entries with color
key, RB_DEPTH_INFO and pitch (`[v192] suppress non-owner Z write`). Performance: pre-QuadList 64
boundary unchanged; after first QuadList batch 2 actual draws (not 1) before Flush/Wait; resources
held to fence completion. Small batch is deliberate after v163 batch8 MMU. Build192 NRO
115,478,128B SHA F5F00D57309B548E3CDCA87DE51D5FABB807833F149BF72A7A77624EAA0BFECA; zip
46,975,346B SHA 8F117B1D5DADF7808487D5EC3111FFCFAC40D568AD4B27E8F53962D4942B7EAA.
README_wfc_method_192_vulkan_wfc_depth_owner_batch2.md. Cleanup #13 is applied after v193; next
cleanup after completing v198.

v192 DEVICE TESTED: no MMU/device-lost. Shared-depth-write suppression reached90k and post-QuadList
batch2 ran, but no visual/performance fix: later probes 1E1g3/3C2g3 1040 stayed zero, FINAL alpha0;
fps samples2.0–4.2, Presentar windows272.76/357.78ms. Retained as a negative node.

v193 Deko3D-only comparison build: changed `repos/rexglue-sdk/src/x360/deko/dibujos.cpp` gamma
mask mapping to follow fetch swizzle. Device test: black scene layer remains; no gamma-swizzle
mask-change log hit, generic signed/gamma warning remains. Therefore this did not fix the reported
scene issue. NRO99147376B SHA A2453CC202FE960958653716817FE33038193555EBA27F93FF2310D3F530DCCB;
zip43419947B SHA84662B6D2499E3613F9A181DAADFA3C9F0B1ECDC34A06E8B42B13F505B0F2C57.

v194 Deko3D-only candidate: Deko `dibujos.cpp` packs post-swizzle per-channel 2-bit TextureSign
values to shared UBO words120/121/124/125; 138 PS shader sources now decode `kUnsignedBiased` as
2*u-1 and preserve existing PWL gamma. DkImageView swizzle is accounted for before packing. Signed
TextureSign remains explicitly unsupported and is warned, not faked as 2*u-1. Rebuilt/validated
251-entry shader pack (106 VS,145 PS), NRO99147376B SHA EF66093ADC4B5662B2F13C000857D3190B1DDB0DE74AAF2B510C09E2D842D7D0;
shader pack3769712B SHA7EA2CB7096F120E3A941816436A3EE55A2262A5BCC22FA66594CF0BB3365F3D9;
zip43459227B SHA4F5CA9C207AA00BDBF9C3015C7F8DBC4E0C99142450CEC5A58CDFE1A28750C28.
README_wfc_method_194_deko3d_unsigned_biased.md. v97 remains unchanged.

v194 DEVICE TESTED: Deko black layer remains; no device lost/MMU. Trace probes show `biased`
masks zero on sampled draw0s, but `[v194] 4 signed TextureSign channels remain unhandled` on
targets1E1/45A. Frame2280 3C2 full capture remains a dark environment with only bright objects;
this candidate did not solve it. Logs and full PPM probes archived `history_logs/v194_deko_logs/`.

v195 Deko-only candidate: add DkImageView format override/cache-key and use compatible SNORM views
only when every raw host channel used by the fetch is TextureSign::kSigned (R/RG/RGBA8/16 and
BC4/BC5 mappings). Mixed or unsupported formats remain unsigned and warn; no `2*u-1` approximation
for signed. Keep v194's shader-side unsigned-biased `2*u-1` decode and gamma path. Build195 passed;
NRO99151472B SHA744C76D48F82F1C55227878D2E48ECC24F8774515C04C78E6BB73DC8B5249913;
shader pack3769712B SHA7EA2CB7096F120E3A941816436A3EE55A2262A5BCC22FA66594CF0BB3365F3D9;
zip43459861B SHA D169E165387EED0A1AEA595F7AD55A23CCE675E7F61798FB7752708484099704.
README_wfc_method_195_deko3d_signed_view.md.

v195 DEVICE TESTED: black layer remains. No `[v195] signed SNORM texture view` hit; one
`TextureSign::kSigned mixed/incompatible resolved format` warning occurred for a resolved-format
fetch. The v195 all-channels-signed rule did not create the paired view needed for mixed fetches.

v196 Deko candidate: pair a compatible SNORM view in existing binding16+sampler for 2D fetches;
rewrite 545 HLSL sample wrappers across 138 PS to fetch signed only under `kSpecSignedFetch` bit
0x800 and per-sampler `kSigned` mode, then select per output channel. If a shader uses shadow-min
pair slot or a format has no compatible signed view, host suppresses signed mode and logs exact
fetch/format/swizzle; cube/3D signed modes still fall back. Float-format signed samples use the same
float view. v194 gamma + unsigned-biased decode remains. Shader pack validated 251 entries, build
196 passed. NRO99151472B SHA AAAD241E3B4E5BA6E0D8AB7100465DAF58D7406E2100BE4692026D13C8A7C7E1;
shader pack4006660B SHA48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C;
zip43546789B SHA E504B4D103A80B21F25C543B6DE61465C617E9E915643E980A089C87ED14A499.
README_wfc_method_196_deko3d_signed_pair.md.

v196 DEVICE TESTED: scene still black; 3C2 samples were all zero at frame2520. No error/MMU. It
did not show signed-pair diagnostics in the saved log. Inspecting source and log found a separate
definite probe side effect: `probe_skip_small` skips PS A4599BE9C5E24809 (HLSL samples S0/S1 and
writes RGB) and PS453AC116E03EB5AE (sampled) on each 120-frame 3C2 probe. At frame2400/2520 both
are explicitly `skip true`; these are actual draws and their omission falsifies the saved 3C2/FINAL
captures. v197 sets probe_skip_small=false, leaving readback but executing both draws.

v197 Deko-only candidate built. User attempted launch, but no title log was created. Atmosphere
report: `Result 0xCD59 (2345-0102)`, `User Break`, PC t3dotm+0x54e1aa4. Symbolicated against
unstripped v197 ELF: PC is `svcBreak`, caller `diagAbortWithResult`; stack returns through
`fsdev_chdir` called by `chdir(argv0 directory)` in `__libnx_init_cwd` before main/renderer. User
reports other homebrew launches normally and says ProgramID05076... is assigned by the frontend;
so this is likely that frontend's argv0/CWD path or access context, not a global SD-card failure.
v197 graphics remain UNVERIFIED.
NRO99151472B SHA
1D55629DFF2298177370D079E25CF65552744E976D92C4EC285356A04A29DBB8; shader pack unchanged; ZIP
43546353B SHA73F32145341CBF09F4F90FCB74348C9CCFC6FA2DF1F657B63B2365DBFDBD8F76.
README_wfc_method_197_deko3d_no_probe_skip.md.

v198 frontend-cwd workaround was DEVICE TESTED via Sphaira path
`sdmc:/switch/Transformers3DOTM/T3DOTM.nro`; it still crashes before main, so no renderer log.
Symbolicated stack now reaches `RexSwitchCrashHooksInit` -> `mkdir(logs/rex)` -> `fsdev_mkdir`.
This confirms the initial chdir bypass only exposed the next startup failure: FS/SD services are
not mounted before ReX static constructors in this frontend launch context. Not a Deko draw crash.
See README_wfc_method_198_deko3d_frontend_cwd.md.

v199 Deko-only candidate adds strong `__appInit` before constructors: SM/applet/HID/time/FS init,
`fsdevMountSdmc`, then `__libnx_init_cwd`, followed by optional window/user hooks. User tested;
the new report shows FS init got past the v198 mkdir crash but then `__libnx_init_cwd -> chdir(argv0)
-> fsdev_chdir` still aborts. No renderer/main log; graphics untested.
NRO99151472B SHA 8B18C3A32155895B720C0DBE823EB424601B57258217BFE8DE2766D5A8744626;
shader pack4006660B SHA48AC7E0360585713778FACD77E9460DC343F717E2F72ACED05861BADF5A99D9C;
zip43546382B SHA5B351DEA367966780294EB2AB35C7AB0D03025DFF63F0D77105B04F60FE65453.
README_wfc_method_199_deko3d_fs_init.md.

v200 combines v199 FS-before-constructors with v198's one-time chdir bypass. User tested; it still
breaks in the pre-main `RexSwitchCrashHooksInit -> mkdir(logs/rex) -> fsdev_mkdir` path. v200 did
not include the later `REXGLUE_SWITCH_NO_STARTUP_FILE_LOGS` define. NRO99155568B SHA
FCB6B13D7002E4BA5D0AE1C6CC7623A12BCB9B60DF444D5D6CA0D4640F8D8B00; shader pack same as v196;
ZIP43547769B SHA0DA70D41E483FFB1B22EF13C9D1FE1F106D49224C1E4EB976258616291F38B8E.
README_wfc_method_200_deko3d_frontend_startup.md. Next mandated cleanup after v203.

Libnx upgrade hypothesis: pacman log shows libnx `4.9.0-1 -> 4.12.0-1` at
2026-12-21 18:22:24 +0800. v196 NRO was built at 18:21:54 (30 seconds before) and ran successfully;
v197 NRO was built at 21:26:37 and is the first reported startup failure. v197's code delta was
only the Deko probe draw suppression, not startup. User confirms the adjacent T2ROTF port identified
the same failure mode: libnx 4.12 upgrade followed by relinking without a full SDK rebuild. We
cancelled the private libnx4.9 comparison. pacman later recorded a 4.12->4.9 downgrade at 23:21;
current system libnx is 4.9. We extracted cached libnx4.12 privately, cleared shared Switch SDK
outputs, and completed a clean ReXGlue/T3DOTM build in `out/switch-deko-201-libnx412` using the
private 4.12 include/lib/linker-script paths. The old 4.9 comparison job was stopped; no global
package changes are being made. Build201 NRO99151472B SHA
9CF23240E9FEB4B10CF8D88810C0D8F654E949C82F55F7747DD526CCB2701A89; ZIP43545200B SHA
773365EF085DCD4056558125D6C7FD4408660F76AD5D6556024CE3BDFE6C4985. Uses same v196 shader pack.
Startup macros disable ReX crash-hook file writes during static constructors.

v201 DEVICE TESTED: still crash, no game/ReX log, only Atmosphère. The report is deeper than before:
main -> ReXApp::OnInitialize -> ReXApp::SetupEnvironment -> rex::filesystem::GetExecutableFolder
-> GetExecutablePath -> stat -> fsdev_stat -> fsFsGetEntryType, then ReX handler aborts. Thus the
clean 4.12 build reaches ReX startup but our old v198-v200 workaround skipping chdir prevented the
default filesystem device setup, causing stat on the rooted `/switch/...` path to fault.

v202 restores standard libnx startup on the clean 4.12 build: removes custom strong __appInit,
--wrap=chdir and REXGLUE_SWITCH_NO_STARTUP_FILE_LOGS, restoring default libnx init and normal ReX
crash-hook logs. Built successfully; ELF has weak default __appInit and no __wrap_chdir. NRO SHA
B441339B987BFDC5792493A7D62F72E480B039356822B5621B0C09FC010D9B54; ZIP SHA
C35D13B29470FCC432FA76A5096A89F919E62A8511DC108E9CB5A5B81E4AD15F.
README_wfc_method_202_deko_libnx412_standard_startup.md.

v202 DEVICE TESTED: still only Atmosphère crash, no game/ReX log. Symbolicated stack:
default __appInit -> __libnx_init_cwd -> chdir(sdmc:/switch/Transformers3DOTM) -> fsdev_chdir
-> ReX exception handler -> diagAbortWithResult. Thus clean 4.12 did not fix the frontend chdir;
the old --wrap=chdir was not the root cause.

v203 restores custom FS appInit but never calls __libnx_init_cwd (no chdir), and changes Switch
GetExecutablePath to preserve `sdmc:/...` without stat on the stripped rooted path. This avoids
both v202's chdir fault and v201's default-device stat fault. ReX crash-hook logging restored.
Built; ELF has strong custom __appInit, no __wrap_chdir. NRO SHA
3CE678B1E6E8208BF7790EE690C01D38255379C425FD990E1E5D1FCB8C5145AB; ZIP SHA
965CCD8906F1515AAA9A9FB1714C8FDEC87168671CD2CDE0C3487D08DBF14285. NOT YET DEVICE TESTED.
README_wfc_method_203_deko_libnx412_device_path.md.

v203 DEVICE TESTED: still only Atmosphère crash/no logs; stack `RexSwitchCrashHooksInit -> mkdir
logs/rex -> fsdev_mkdir`. Custom __appInit unconditionally called hidInitialize; libnx 4.12 default
skips hidInitialize when __nx_applet_type == AppletType_Application. HID failed and returned early
before fsInitialize/fsdevMountSdmc, so FS was never mounted.

v204 mirrors default Application-mode HID skip, then runs time/init_time/fsInitialize/fsdevMountSdmc
without calling __libnx_init_cwd; retains device-qualified ReX paths and normal logs. Built. NRO
SHA E1C0C2516A597A70D24534074F423FD54F05A0FB777D82ABED768D4592E34F83; ZIP SHA
E64E2EC03B7A9606CAB6E0AB238FAD0EBF788E65D9D07EB37015D50EFB1DEC9E. NOT YET DEVICE TESTED.
README_wfc_method_204_deko_libnx412_fs_init.md.

v204 DEVICE TESTED: still only Atmosphère crash/no logs; stack still RexSwitchCrashHooksInit ->
mkdir(logs/rex) -> fsdev_mkdir -> fsFsCreateDirectory. Optional applet/time init failures could
still return early before fsInitialize/fsdevMountSdmc.

v205 removes early returns after applet/HID/time failures and always attempts fsInitialize plus
fsdevMountSdmc; aborts with the actual libnx rc only if FS/SD init fails. Keeps cwd skip, sdmc path
and ReX logs. Built. NRO SHA 35F9E3C740ECF18459514464EF151E3292C7380134EED8334D6D6D56E51540D2; ZIP
SHA A05A5EC77605E4868832960597D5152F3BDEDCD8AB7CFADD167ABB98A54965E1. NOT YET DEVICE TESTED.
README_wfc_method_205_deko_libnx412_fs_guaranteed.md.

v205 DEVICE TESTED: still same fsdev_mkdir crash in RexSwitchCrashHooksInit. Since fsInitialize/mount
failure would abort in __appInit, FS init/mount succeeded; the constructor's mkdir itself is the
remaining fault. v206 re-enables REXGLUE_SWITCH_NO_STARTUP_FILE_LOGS to skip constructor log writes
and keeps v205 FS init, cwd skip, and sdmc path handling. Built. NRO SHA
8F67AF8DABAFAD7240681518678BEECDF9392913F3D3318D7E2DF5134AC4A3C2; ZIP SHA
CE02C780CCAE147FCB7AB2E1E1B678BFD6D65EE611D9A58FF16EE1BB99512453. NOT YET DEVICE TESTED.
README_wfc_method_206_deko_libnx412_post_fs_init.md.

v206 DEVICE TESTED: startup now reaches main -> ReXApp::OnInitialize -> SetupEnvironment ->
OnConfigurePaths, then faults in std::filesystem::status(folder/"update") -> fsdev_stat ->
fsFsGetEntryType. FS init/mount succeeded. libnx 4.12 fs.c has sessionmgrAttachClient returning <0
-> __builtin_unreachable() in _fsObjectDispatchImpl; default __nx_fs_num_sessions is only 3 while
ReX has background threads during SetupEnvironment.

v207 overrides __nx_fs_num_sessions=32 (strong data symbol in runtime_app_init.cpp), keeping v206's
cwd skip, sdmc path, FS init and startup log bypass. Built. NRO SHA
E8DDC3AF87A4CB86B1EE47E96E1B06A77BD94F73B59B9B29549FB1268E236768; ZIP SHA
F565BA962614F55B69324CB379287FE27EA17EC415B1923AA6FAB63B5094E9EB. NOT YET DEVICE TESTED.
README_wfc_method_207_deko_libnx412_fs_sessions.md.

v208 STRATEGIC RESET: after v197's libnx 4.9->4.12 upgrade, even full 4.12 rebuilds kept faulting
inside FS commands (mkdir/stat/chdir). v196 was the last device-proven boot and used libnx 4.9;
the installed package is again libnx 4.9.0-1. v208 reverts ALL 4.12 startup workarounds (no
runtime_app_init, no custom __appInit, no wrap chdir, no NO_STARTUP_FILE_LOGS, no sessions override,
GetExecutablePath back to original v196 logic), copies libnx 4.9 into a private sysroot, clears
repos/rexglue-sdk/out/switch-arm64 and rebuilds all 979 steps from scratch in
out/switch-deko-208-libnx49. build.ninja contains zero libnx412 references and 971 libnx49
references; ELF __appInit and __nx_fs_num_sessions are weak defaults, no __wrap_chdir. Deko3D
render fixes retained; Vulkan WFC source and original v97 untouched. NRO SHA
5A0C5311020FAABD7D64DAD90D44210F90F655C82C8F6A553D95FD3BB40DDF7D; ZIP SHA
2254566C7766BFB2A7D01DF1A437E0E98F1F6B003E8B11A3B53D4E44ED76E67D. NOT YET DEVICE TESTED.
README_wfc_method_208_deko_clean_libnx49.md. v207 was built but never tested.

v208 DEVICE TESTED (2026-12-22 ~15:46): BOOT FIXED. Clean full libnx 4.9 rebuild produced complete
logs: t3dotm_001.log 1,397,339B, rex_stderr.log 3,034B, t3dotm-shaders-208.xsh 133,856B. Startup
crash is gone. FINALfull f2280 has content (character/HUD/environment); original saved gameplay
still looks dark: avg RGB (17.0,16.4,16.3), 66.9% max<=8, versus v97 reference gameplay f3360 avg
(53.7,48.4,40.8) and 65.2% dark. v208 is the first build to actually render with the v194-v196 pack
(v197-v207 all failed startup); that pack was never hardware-tested for visuals.

v209 WAS WITHDRAWN. User corrected that v97 itself still had the black layer, so treating the v97
shader pack as a known-good visual baseline was wrong. Its package, README, zip and rollback copy
were deleted. v208 only proves the startup fix; it does not prove the black layer is gone. v208 and
v97 share the black layer, so the v194-v196 shader rewrite cannot be blamed on that evidence.
v208 logs remain archived in history_logs/v208_deko_logs/.

User clarified the actual split: Vulkan WFC has no black layer but wrong model layering/scene;
Deko has correct model layering but the black layer. Therefore only Vulkan's full-visibility
depth handling is transferable; v181 depth ALWAYS must not be ported because it would sacrifice
Deko's correct occlusion. v210 keeps real guest depth compare/write and fixes the per-frame depth
reset: v208 created/used base-000 scene depth targets with pitches 1040,1280,520,640, but Deko's
end-frame clear only handled (fmt1,pitch1040). Other targets were cleared only when created, so
stale nearest Z rejected new sky/background/model fragments. Clear ALL base-000 scene depth
targets every frame; shadow/effect depths on other bases keep their lifetime. deko3d command
buffers already cover the depth barriers Vulkan v178 needed. Built on the clean libnx 4.9 SDK.
NRO SHA C84B5CF34DECAE61107A61C7F0C177026176D915584B5346DEF0CD2DE7A4795C; shader pack same as
v208; ZIP SHA EB3DC1024E36E0C3D643A555054E89896294F533A092214225C7CA2E53AFB2BA.
NOT YET DEVICE TESTED. README_wfc_method_210_deko3d_all_depth_clear.md.
