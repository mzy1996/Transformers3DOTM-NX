#!/usr/bin/env python3
"""Compile all extracted T3DOTM Xenos shaders in parallel and merge with verified v256 pack."""
from __future__ import annotations

import concurrent.futures
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import time

sys.path.insert(0, r"J:\XBOX360 port\Transformers Dark of the Moon\repos\transformers-war-for-cybertron-nx\tools")
sys.path.insert(0, r"J:\XBOX360 port\Transformers Dark of the Moon\t3dotm-nx-ultimate\wfc\tools")

import wfc_shaders as ws
import patch_wfc_unsigned_biased as pub
import patch_wfc_signed_views as psv

MASKED_DEAD_VFETCH_RE = re.compile(r"(?m)^[ \t]*r\d+\.\s*=\s*[^\n;]+\.;[ \t]*$")
LOOP_REG_RE = re.compile(r"\bi(?:31|30|29|28|[0-9]|[12][0-9])\.x\b")


def load_xsh_unlimited(path: Path):
    data = path.read_bytes()
    if not data.startswith(ws.CAPTURE_HEADER):
        raise ValueError(f"Bad XESH header in {path}")
    off = len(ws.CAPTURE_HEADER)
    out = {}
    while off < len(data):
        key, flags = struct.unpack_from("<QI", data, off)
        off += 12
        pixel = bool(flags >> 31)
        dwords = flags & 0x7FFFFFFF
        code = data[off:off + dwords * 4]
        off += dwords * 4
        out[(pixel, key)] = code
    return out


def prepare_and_compile_one(item):
    name, pixel, key, code, elements, outputs, hlsl_dir, spv_dir, dxc_exe = item
    src = hlsl_dir / f"{name}.hlsl"
    if not src.is_file():
        return name, None, "no translated HLSL"
    try:
        text = src.read_text(encoding="utf-8")
        if pixel:
            text = text.replace("struct NfsmwBloquePs { float4 v[224]; };",
                                "struct NfsmwBloquePs { float4 v[256]; };")
            text = text.replace("select((INDEX) < 224, g_UboPixel.v[min(INDEX, 223)], 0.0)",
                                "select((INDEX) < 256, g_UboPixel.v[min(INDEX, 255)], 0.0)")
            text = ws.decode_pixel_texture_gamma(text)
            text = LOOP_REG_RE.sub("DS_COMPARTIDA_UINT(504)", text)
            # Apply v194 unsigned-biased + v196 signed-views transforms directly!
            if "wfcDecodeTextureGamma" in text and ws.TEXTURE_GAMMA.splitlines()[0] in text:
                text = text.replace(pub.OLD_MASK, pub.NEW_MASK)
                text, _ = pub.HELPER_RE.subn(pub.NEW_HELPER, text, count=1)
                text, _, _ = psv.transform_hlsl(text, f"{name}.hlsl")
        else:
            text = MASKED_DEAD_VFETCH_RE.sub("\t/* masked dead vfetch */", text)
            text = ws.fix_self_fetches(text)
            ndc_line = "oPos.xy = oPos.xy * g_NdcScale + g_NdcOffset * oPos.w;"
            if text.count(ndc_line) != 1:
                return name, None, f"expected 1 NDC line, got {text.count(ndc_line)}"
            text = text.replace("struct NfsmwBloqueCompartidas { float4 v[31]; };",
                                "struct NfsmwBloqueCompartidas { float4 v[32]; };")
            text = text.replace(
                ndc_line,
                ndc_line + "\n\toPos.z = oPos.z * DS_COMPARTIDA_FLOAT(492) + DS_COMPARTIDA_FLOAT(508) * oPos.w;",
            )

        direction = "in" if pixel else "out"
        for match in reversed(list(ws.VARYING.finditer(text))):
            spaces, declaration, semantic, index = match.groups()
            if declaration.startswith(direction):
                location = int(index) + (16 if semantic == "Color" else 0)
                text = text[:match.start()] + f"{spaces}[[vk::location({location})]] {declaration}" + text[match.end():]

        src.write_text(text, encoding="utf-8", newline="\n")
        spv_path = spv_dir / f"{name}.spv"
        proc = subprocess.run(
            [
                str(dxc_exe), "-spirv", "-T", "ps_6_6" if pixel else "vs_6_6", "-E", "main",
                "-HV", "2021", "-fspv-target-env=vulkan1.2", "-fvk-use-dx-layout",
                "-Werror=parameter-usage", "-Fo", str(spv_path), str(src),
            ],
            capture_output=True, text=True, errors="replace", check=False,
        )
        if proc.returncode != 0:
            return name, None, f"DXC error: {proc.stderr.strip()[:240]}"
        spirv = spv_path.read_bytes()
        kills = ws.shader_kills(spirv)
        sampler_types = {"2D": 12, "3D": 13, "Cube": 14}
        samplers = sorted({(int(reg), sampler_types[dim]) for reg, dim in ws.SAMPLER.findall(text)})
        meta = [int(pixel), len(code) // 4, len(spirv) // 4, len(elements), len(samplers), outputs, kills]
        elem_bytes = b"".join(struct.pack("<HBB", *el) for el in elements)
        samp_bytes = b"".join(struct.pack("<HH", *sa) for sa in samplers)
        return name, [meta, key, elem_bytes, samp_bytes, code, spirv], None
    except Exception as exc:
        return name, None, str(exc)


def main():
    t0 = time.time()
    work = Path(r"J:\XBOX360 port\Transformers Dark of the Moon\t3dotm-nx-ultimate\out\shader_extract_work\full_build")
    base_pack = Path(r"J:\XBOX360 port\Transformers Dark of the Moon\t3dotm-nx-ultimate\out\package256_capture_all_untranslated\t3dotm-shaders.bin")
    scan_xsh = Path(r"J:\XBOX360 port\Transformers Dark of the Moon\t3dotm-nx-ultimate\out\shader_extract_work\all_game_scan.xsh")
    ds_hlsl = Path(r"J:\XBOX360 port\Transformers Dark of the Moon\t3dotm-wfc\tools\ds_hlsl\ds_hlsl.exe")
    common_h = Path(r"J:\XBOX360 port\Transformers Dark of the Moon\repos\XMOW-nx\tools\shaders\src\XenosRecomp\shader_common.h")
    dxc_exe = Path(r"J:\XBOX360 port\Transformers Dark of the Moon\t3dotm-nx\out\deps\dxc18\bin\x64\dxc.exe")
    out_pack = Path(r"J:\XBOX360 port\Transformers Dark of the Moon\t3dotm-nx-ultimate\out\shader_extract_work\t3dotm-shaders-full.bin")

    existing_recs = pub.parse_records(base_pack.read_bytes())
    existing_keys = {(bool(r[0][0]), r[1]) for r in existing_recs}
    print(f"Loaded {len(existing_recs)} verified base shaders from v256.")

    scanned = load_xsh_unlimited(scan_xsh)
    new_programs = {k: v for k, v in scanned.items() if k not in existing_keys}
    print(f"Scanned {len(scanned)} shaders; {len(new_programs)} are new beyond v256.")

    cont_dir = work / "containers"
    hlsl_dir = work / "hlsl"
    spv_dir = work / "spv"
    for d in (cont_dir, hlsl_dir, spv_dir):
        if d.exists():
            for f in d.iterdir():
                f.unlink()
        else:
            d.mkdir(parents=True)

    todo = []
    skipped_make = 0
    for (pixel, key), code in sorted(new_programs.items()):
        name = f"{'ps' if pixel else 'vs'}_{key:016x}"
        try:
            container, elements, outputs = ws.make_container(pixel, code)
        except Exception as exc:
            skipped_make += 1
            if skipped_make <= 10:
                print(f"  make_container skip {name}: {exc}")
            continue
        (cont_dir / f"{name}.bin").write_bytes(container)
        todo.append((name, pixel, key, code, elements, outputs, hlsl_dir, spv_dir, dxc_exe))

    print(f"Wrote {len(todo)} containers (skipped {skipped_make}) in {time.time()-t0:.1f}s. Running ds_hlsl...")
    t1 = time.time()
    res = subprocess.run([str(ds_hlsl), str(cont_dir), str(hlsl_dir), str(common_h), "--saltos-lineales"],
                         capture_output=True, text=True, errors="replace")
    print(f"ds_hlsl finished in {time.time()-t1:.1f}s (rc={res.returncode}).")

    t2 = time.time()
    workers = min(16, (os.cpu_count() or 8))
    print(f"Compiling {len(todo)} HLSL shaders to SPIR-V with {workers} parallel DXC workers...")
    compiled_new = []
    failures = []
    done = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
        for name, rec, err in pool.map(prepare_and_compile_one, todo, chunksize=8):
            done += 1
            if rec is not None:
                compiled_new.append(rec)
            else:
                failures.append((name, err))
            if done % 1000 == 0 or done == len(todo):
                print(f"  progress: {done}/{len(todo)} (ok={len(compiled_new)}, fail={len(failures)}, {time.time()-t2:.1f}s)",
                      flush=True)

    all_records = existing_recs + compiled_new
    packed = pub.pack_records(all_records)
    out_pack.write_bytes(packed)
    vs_cnt = sum(1 for r in all_records if r[0][0] == 0)
    ps_cnt = sum(1 for r in all_records if r[0][0] == 1)
    print(f"DONE in {time.time()-t0:.1f}s! Packed {len(all_records)} total shaders ({vs_cnt} VS, {ps_cnt} PS), "
          f"{len(packed):,} bytes -> {out_pack}")
    if failures:
        print(f"Failures ({len(failures)}):")
        for n, e in failures[:25]:
            print(f"  {n}: {e}")


if __name__ == "__main__":
    main()
