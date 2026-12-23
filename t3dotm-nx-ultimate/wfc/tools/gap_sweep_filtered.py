#!/usr/bin/env python3
"""Dry-run gap_sweep with candidates that overlap existing sized override boundaries removed.

The stock gap_sweep dry-run added all 2665 candidates to the scratch overrides and rexglue refused to
load the manifest ("Overlapping boundaries": e.g. 0x831F6BE8+0xE4 overlaps 0x831F6C48+0x0).
Those 124 candidates are already inside a manually declared override range, so drop them and try
the remaining 2541 candidates once.  Outputs go to t3dotm-nx/out/gapsweep_wfc/filtered1.
"""
import os
import re
import sys

ROOT = r"J:\XBOX360 port\Transformers Dark of the Moon"
NX = os.path.join(ROOT, "t3dotm-nx")
sys.path.insert(0, os.path.join(NX, "tools"))
import gap_sweep
import pointer_fixpoint as pf

img = open(os.path.join(NX, "out", "renut_image.bin"), "rb").read()
gaps = []
for line in open(os.path.join(ROOT, "t3dotm-wfc", "out", "gaps_candidates.toml"), encoding="utf-8"):
    m = re.search(r'"(0x[0-9A-Fa-f]+)" = \{ \}\s+#\s+(\d+) bytes', line)
    if m:
        gaps.append((int(m.group(1), 16), int(m.group(2))))

cands = gap_sweep.candidates(img, gaps, 0x82500000, 0x83823B5C)

ov = open(os.path.join(NX, "app", "overrides.toml"), encoding="utf-8").read()
ranges = []
for m in re.finditer(r'"(0x[0-9A-Fa-f]+)"\s*=\s*\{\s*(?:size\s*=\s*(0x[0-9A-Fa-f]+))?\s*\}', ov):
    a = int(m.group(1), 16)
    s = int(m.group(2), 16) if m.group(2) else 0
    if s:
        ranges.append((a, a + s))


def inside(a):
    return any(lo <= a < hi for lo, hi in ranges)


kept = {a: v for a, v in cands.items() if not inside(a)}
print("candidates", len(cands), "dropped inside sized overrides", len(cands) - len(kept), "kept", len(kept), flush=True)

pf.CODE_LO, pf.CODE_HI = pf.code_range()
rexglue = os.path.join(NX, "sdk.BAK-v72", "out", "win-amd64", "rexglue.exe")
d = os.path.join(NX, "out", "gapsweep_wfc", "filtered1")
os.makedirs(d, exist_ok=True)
gen, log = pf.scratch_codegen(rexglue, d, kept)
print("codegen done", gen, flush=True)
pf._owner_cache.clear()
accepted, rejected, notes = pf.classify(gen, log, kept)
reasons = {}
for why in rejected.values():
    reasons[why] = reasons.get(why, 0) + 1
print("accepted", len(accepted), "rejected", reasons, flush=True)
with open(os.path.join(d, "accepted.txt"), "w", encoding="utf-8") as f:
    for a in sorted(accepted):
        f.write("0x%08X | " % a + " ; ".join(accepted[a]) + "\n")
with open(os.path.join(d, "rejected.txt"), "w", encoding="utf-8") as f:
    for a in sorted(rejected):
        f.write("0x%08X %s\n" % (a, rejected[a]))
