#!/usr/bin/env python3
"""Rebuild WFC PS shaders so kSigned samples use the paired SNORM texture view.

Input pack is the v194 pack (gamma + unsigned-biased already implemented); input HLSL is the
matching shader_work194/hlsl directory. For 2D fetches, rewrite the existing decode wrapper to
sample the secondary binding (16 + sampler) only when the kSigned specialization is active and
that sampler has a signed component. Non-2D fetches stay on the old path; host code only advertises
signed mode when a valid paired view is available.
"""
from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys

# Shared v194 pack parser/repacker; it preserves all Xenos microcode and metadata.
from patch_wfc_unsigned_biased import parse_records, pack_records

HELPER_RE = re.compile(r"float4 wfcDecodeTextureGamma\(float4 sampleValue, uint mask\)\s*\{.*?\n\}", re.S)
NEW_HELPERS = """float4 wfcDecodeTextureSigns(float4 sampleValue, float4 signedSample, uint mask)
{
    [branch] if (!(g_SpecConstants() & 0xC00u) || mask == 0)
        return sampleValue;
    uint4 textureSign = uint4(mask & 3u, (mask >> 2) & 3u, (mask >> 4) & 3u, (mask >> 6) & 3u);
    float4 x = saturate(select(isnan(sampleValue), 0.0, sampleValue)) * 255.0;
    float4 scale = select(x >= 192.0, 8.0, select(x >= 96.0, 4.0, select(x >= 64.0, 2.0, 1.0)));
    float4 offset = select(x >= 192.0, -1024.0, select(x >= 96.0, -256.0, select(x >= 64.0, -64.0, 0.0)));
    precise float4 decoded = x * scale + offset;
    decoded = (decoded + trunc(decoded * scale / 1024.0)) / 1023.0;
    float4 result = select(textureSign == 3u, decoded, sampleValue);
    precise float4 biased = sampleValue * 2.0;
    biased = biased - 1.0;
    result = select(textureSign == 2u, biased, result);
    return select(textureSign == 1u, signedSample, result);
}

float4 wfcDecodeTextureGamma(float4 sampleValue, uint mask)
{
    // Cube/3D fetches have no secondary view in this port. Host clears unsupported signed bits;
    // gamma and unsigned-biased still decode from the primary unsigned view.
    return wfcDecodeTextureSigns(sampleValue, sampleValue, mask);
}

float4 wfcDecodeTexture2D(Texture2D<float4> texture, Texture2D<float4> signedTexture,
                          SamplerState samplerState, float2 texCoord, float2 offset,
                          float2 invSize, uint mask)
{
    float4 sampleValue = tfetch2D(texture, samplerState, texCoord, offset, invSize);
    float4 sampleSigned = sampleValue;
    uint4 textureSign = uint4(mask & 3u, (mask >> 2) & 3u, (mask >> 4) & 3u, (mask >> 6) & 3u);
    [branch] if ((g_SpecConstants() & 0x800u) && any(textureSign == 1u))
        sampleSigned = tfetch2D(signedTexture, samplerState, texCoord, offset, invSize);
    return wfcDecodeTextureSigns(sampleValue, sampleSigned, mask);
}"""


def matching_paren(text: str, open_pos: int) -> int:
    depth = 0
    for i in range(open_pos, len(text)):
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
            if depth == 0:
                return i
    return -1


def split_args(text: str) -> list[str]:
    out: list[str] = []
    start = 0
    depth = 0
    for i, char in enumerate(text):
        if char == "(":
            depth += 1
        elif char == ")":
            depth -= 1
        elif char == "," and depth == 0:
            out.append(text[start:i].strip())
            start = i + 1
    out.append(text[start:].strip())
    return out


def transform_hlsl(text: str, name: str) -> tuple[str, int, int]:
    text, helper_count = HELPER_RE.subn(NEW_HELPERS, text, count=1)
    if helper_count != 1:
        raise ValueError(f"expected one v194 sign helper in {name}")
    main_pos = text.find("void main(")
    if main_pos < 0:
        raise ValueError(f"missing main in {name}")
    prefix, body = text[:main_pos], text[main_pos:]
    replacements: list[tuple[int, int, str]] = []
    skipped = 0
    for match in re.finditer(r"\bwfcDecodeTextureGamma\s*\(", body):
        open_pos = match.end() - 1
        close_pos = matching_paren(body, open_pos)
        if close_pos < 0:
            raise ValueError(f"unclosed decode wrapper in {name}")
        args = split_args(body[open_pos + 1:close_pos])
        if len(args) != 2:
            raise ValueError(f"unexpected decode arguments in {name}: {len(args)}")
        sample_call = args[0]
        call_match = re.match(r"tfetch2D\s*\(", sample_call)
        mask_match = re.fullmatch(r"WfcGammaMask\((\d+)\)", args[1])
        if not call_match or not mask_match:
            skipped += 1
            continue
        fetch_open = call_match.end() - 1
        fetch_close = matching_paren(sample_call, fetch_open)
        if fetch_close != len(sample_call) - 1:
            skipped += 1
            continue
        fetch_args = split_args(sample_call[fetch_open + 1:fetch_close])
        if len(fetch_args) != 5:
            raise ValueError(f"unexpected tfetch2D arity in {name}: {len(fetch_args)}")
        slot = int(mask_match.group(1))
        texture = fetch_args[0]
        sampler = fetch_args[1]
        if texture != f"g_S{slot}_Texture2DDescriptorIndex" or sampler != f"g_S{slot}_SamplerDescriptorIndex":
            skipped += 1
            continue
        pair_texture = f"g_S{slot}_Texture3DDescriptorIndex"
        new_call = (
            f"wfcDecodeTexture2D({texture}, {pair_texture}, {sampler}, "
            f"{fetch_args[2]}, {fetch_args[3]}, {fetch_args[4]}, {args[1]})"
        )
        replacements.append((match.start(), close_pos + 1, new_call))
    for start, end, replacement in reversed(replacements):
        body = body[:start] + replacement + body[end:]
    return prefix + body, len(replacements), skipped


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pack", required=True, help="input v194 WFCS shader pack")
    ap.add_argument("--hlsl", required=True, help="matching v194 HLSL directory")
    ap.add_argument("--dxc", required=True, help="DXC executable")
    ap.add_argument("--work", required=True, help="scratch output directory")
    ap.add_argument("--out", required=True, help="output v196 WFCS shader pack")
    args = ap.parse_args()

    work = pathlib.Path(args.work)
    hlsl_out = work / "hlsl"
    spv_out = work / "spv"
    hlsl_out.mkdir(parents=True, exist_ok=True)
    spv_out.mkdir(parents=True, exist_ok=True)
    records = parse_records(pathlib.Path(args.pack).read_bytes())
    patched = 0
    rewritten = 0
    skipped = 0
    for rec in records:
        meta, key, _, _, _, _ = rec
        if meta[0] != 1:
            continue
        src = pathlib.Path(args.hlsl) / f"ps_{key:016x}.hlsl"
        if not src.is_file():
            # The seven non-textured/empty PS shaders are not emitted into shader_work194/hlsl
            # because v194 had no sign decoder to patch in them. Leave their SPIR-V unchanged.
            continue
        text = src.read_text(encoding="utf-8")
        if "wfcDecodeTextureGamma" not in text or "#define WfcGammaMask(SLOT)" not in text:
            continue
        updated, calls, skip_calls = transform_hlsl(text, src.name)
        rewritten += calls
        skipped += skip_calls
        patched_hlsl = hlsl_out / src.name
        patched_hlsl.write_text(updated, encoding="utf-8", newline="\n")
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
    if not patched or not rewritten:
        raise ValueError(f"no shaders/calls patched: shaders={patched}, 2D calls={rewritten}")
    result = pack_records(records)
    out = pathlib.Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(result)
    print(f"patched {patched} PS; rewrote {rewritten} 2D fetch wrappers; left {skipped} non-2D/other wrappers; "
          f"{len(records)} pack entries; {len(result)} bytes -> {out}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"patch_wfc_signed_views: {exc}", file=sys.stderr)
        raise SystemExit(1)
