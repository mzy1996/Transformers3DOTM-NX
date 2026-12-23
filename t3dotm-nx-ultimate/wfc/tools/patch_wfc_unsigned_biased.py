#!/usr/bin/env python3
"""Rebuild only Deko3D WFC pixel-shader SPIR-V with TextureSign::kUnsignedBiased decoding.

Input is the v193 WFC shader pack and its dumped HLSL. Existing HLSL already wraps every
pixel-shader texture fetch in wfcDecodeTextureGamma(sample, WfcGammaMask(slot)); this script
changes the mask to carry 2 bits per post-swizzle output component and extends that helper to
apply kUnsignedBiased as `2*u-1`, while preserving the existing gamma conversion. Non-target
shaders and all Xenos microcode/metadata bytes are copied unchanged.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import re
import struct
import subprocess
import sys

SIGNATURE = b"WFCS\x01\x00\x00\x00"
OLD_MASK = "#define WfcGammaMask(SLOT) ((DS_COMPARTIDA_UINT(496 + 4 * ((SLOT) / 8)) >> (4 * ((SLOT) % 8))) & 15u)"
NEW_MASK = "#define WfcGammaMask(SLOT) ((DS_COMPARTIDA_UINT(480 + 4 * ((SLOT) / 4) + 8 * ((SLOT) / 8)) >> (8 * ((SLOT) % 4))) & 255u)"
HELPER_RE = re.compile(
    r"float4 wfcDecodeTextureGamma\(float4 sampleValue, uint mask\)\s*\{.*?\n\}", re.S
)
NEW_HELPER = """float4 wfcDecodeTextureGamma(float4 sampleValue, uint mask)
{
    [branch] if (!(g_SpecConstants() & 0x400u) || mask == 0)
        return sampleValue;
    uint4 textureSign = uint4(mask & 3u, (mask >> 2) & 3u, (mask >> 4) & 3u, (mask >> 6) & 3u);
    float4 x = saturate(select(isnan(sampleValue), 0.0, sampleValue)) * 255.0;
    float4 scale = select(x >= 192.0, 8.0, select(x >= 96.0, 4.0, select(x >= 64.0, 2.0, 1.0)));
    float4 offset = select(x >= 192.0, -1024.0, select(x >= 96.0, -256.0, select(x >= 64.0, -64.0, 0.0)));
    precise float4 decoded = x * scale + offset;
    decoded = (decoded + trunc(decoded * scale / 1024.0)) / 1023.0;
    float4 signedGamma = select(textureSign == 3u, decoded, sampleValue);
    precise float4 biased = sampleValue * 2.0;
    biased = biased - 1.0;
    return select(textureSign == 2u, biased, signedGamma);
}"""


def parse_records(data: bytes):
    if not data.startswith(SIGNATURE):
        raise ValueError("bad WFC shader pack signature")
    off = len(SIGNATURE)
    records = []
    while off < len(data):
        if off + 36 > len(data):
            raise ValueError(f"truncated metadata at 0x{off:X}")
        meta = list(struct.unpack_from("<7I", data, off))
        off += 28
        key = struct.unpack_from("<Q", data, off)[0]
        off += 8
        pixel, xenos_dw, spirv_dw, elements, samplers, outputs, kills = meta
        if pixel > 1 or xenos_dw == 0 or xenos_dw > 0xFFFF or xenos_dw % 3:
            raise ValueError(f"invalid metadata for {key:016x}")
        if spirv_dw < 5 or elements > 16 or samplers > 16:
            raise ValueError(f"invalid shader sizes for {key:016x}")
        elem_bytes = elements * 4
        sampler_bytes = samplers * 4
        micro_bytes = xenos_dw * 4
        spirv_bytes = spirv_dw * 4
        end = off + elem_bytes + sampler_bytes + micro_bytes + spirv_bytes
        if end > len(data):
            raise ValueError(f"shader body truncated for {key:016x}")
        elements_data = data[off:off + elem_bytes]
        off += elem_bytes
        samplers_data = data[off:off + sampler_bytes]
        off += sampler_bytes
        microcode = data[off:off + micro_bytes]
        off += micro_bytes
        spirv = data[off:off + spirv_bytes]
        off += spirv_bytes
        if spirv[:4] != b"\x03\x02\x23\x07":
            raise ValueError(f"bad SPIR-V magic for {key:016x}")
        records.append([meta, key, elements_data, samplers_data, microcode, spirv])
    if off != len(data):
        raise ValueError("trailing bytes in shader pack")
    return records


def pack_records(records) -> bytes:
    out = bytearray(SIGNATURE)
    for meta, key, elements_data, samplers_data, microcode, spirv in records:
        meta = list(meta)
        if len(spirv) % 4 or spirv[:4] != b"\x03\x02\x23\x07":
            raise ValueError(f"invalid replacement SPIR-V for {key:016x}")
        meta[2] = len(spirv) // 4
        out += struct.pack("<7I", *meta)
        out += struct.pack("<Q", key)
        out += elements_data
        out += samplers_data
        out += microcode
        out += spirv
    return bytes(out)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pack", required=True, help="input WFCS shader pack")
    ap.add_argument("--hlsl", required=True, help="shader_work13/hlsl directory")
    ap.add_argument("--dxc", required=True, help="DXC executable")
    ap.add_argument("--work", required=True, help="scratch output directory")
    ap.add_argument("--out", required=True, help="output t3dotm-shaders.bin")
    args = ap.parse_args()

    work = pathlib.Path(args.work)
    hlsl_out = work / "hlsl"
    spv_out = work / "spv"
    hlsl_out.mkdir(parents=True, exist_ok=True)
    spv_out.mkdir(parents=True, exist_ok=True)
    records = parse_records(pathlib.Path(args.pack).read_bytes())
    patched = 0
    missing_source = []
    for rec in records:
        meta, key, _, _, _, spirv = rec
        if meta[0] != 1:
            continue
        src = pathlib.Path(args.hlsl) / f"ps_{key:016x}.hlsl"
        if not src.is_file():
            missing_source.append(f"ps_{key:016x}")
            continue
        text = src.read_text(encoding="utf-8")
        if "wfcDecodeTextureGamma" not in text or "#define WfcGammaMask(SLOT)" not in text:
            continue
        if text.count(OLD_MASK) != 1:
            raise ValueError(f"expected one WfcGammaMask macro in {src.name}")
        text = text.replace(OLD_MASK, NEW_MASK, 1)
        text, count = HELPER_RE.subn(NEW_HELPER, text, count=1)
        if count != 1:
            raise ValueError(f"expected one gamma helper in {src.name}")
        patched_hlsl = hlsl_out / src.name
        patched_hlsl.write_text(text, encoding="utf-8", newline="\n")
        spv = spv_out / f"ps_{key:016x}.spv"
        command = [
            args.dxc, "-spirv", "-T", "ps_6_6", "-E", "main", "-HV", "2021",
            "-fspv-target-env=vulkan1.2", "-fvk-use-dx-layout", "-Fo", str(spv), str(patched_hlsl),
        ]
        proc = subprocess.run(command, capture_output=True, text=True)
        if proc.returncode != 0:
            raise RuntimeError(f"DXC failed for {src.name}:\n{proc.stdout}\n{proc.stderr}")
        rec[5] = spv.read_bytes()
        patched += 1
    if missing_source:
        raise ValueError(f"missing HLSL for {len(missing_source)} pixel shaders: {missing_source[:5]}")
    if not patched:
        raise ValueError("no pixel shaders were patched")
    result = pack_records(records)
    out = pathlib.Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(result)
    print(f"patched {patched} pixel shaders; {len(records)} pack entries; {len(result)} bytes -> {out}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"patch_wfc_unsigned_biased: {exc}", file=sys.stderr)
        raise SystemExit(1)
