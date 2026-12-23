#!/usr/bin/env python3
"""Apply the 886 accepted gap-sweep functions from the filtered1 scratch codegen to t3dotm-wfc.

- 5 accepted addresses are already manually defined in wfc -> skip.
- 0x826F7F34 is referenced by accepted 0x826F7F18; it was classified 'fragment' only because it reads
  r11 from its caller (a shared tail).  Add it from the scratch listing too (transitive closure).
- Write t3dotm_recomp.extra.cpp (includes pch + master funcs header), append declarations, mappings and
  register calls, and add the file to sources.cmake.
"""
import glob
import os
import re

ROOT = r"J:\XBOX360 port\Transformers Dark of the Moon"
WFCGEN = os.path.join(ROOT, "t3dotm-wfc", "generated")
SCRATCH = os.path.join(ROOT, "t3dotm-nx", "out", "gapsweep_wfc", "filtered1")
GEN = os.path.join(SCRATCH, "gen")

accepted = sorted(int(l.split()[0], 16) for l in open(os.path.join(SCRATCH, "accepted.txt")) if l.strip())
existing = set()
for f in glob.glob(os.path.join(WFCGEN, "t3dotm_recomp.*.cpp")):
    existing.update(int(x, 16) for x in re.findall(r"DEFINE_REX_FUNC\(sub_([0-9A-Fa-f]+)\)", open(f, errors="ignore").read()))

bodies = {}
for f in glob.glob(os.path.join(GEN, "*recomp*.cpp")):
    s = open(f, errors="ignore").read()
    for m in re.finditer(r"DEFINE_REX_FUNC\(sub_([0-9A-Fa-f]+)\) \{\n.*?\n\}\n", s, re.S):
        bodies[int(m.group(1), 16)] = m.group(0)

want = set(accepted) - existing
added_extra = set()
while True:
    refs = set()
    for a in want:
        refs.update(int(x, 16) for x in re.findall(r"\bsub_([0-9A-Fa-f]+)\b", bodies[a]))
    missing = refs - existing - want
    if not missing:
        break
    for a in sorted(missing):
        if a not in bodies:
            raise SystemExit("referenced symbol not in scratch bodies: 0x%08X" % a)
        want.add(a)
        added_extra.add(a)
print("accepted", len(accepted), "new", len(want), "extra closure", [hex(a) for a in sorted(added_extra)])

extra_path = os.path.join(WFCGEN, "t3dotm_recomp.extra.cpp")
if os.path.exists(extra_path):
    raise SystemExit("extra file already exists: " + extra_path)
with open(extra_path, "w", encoding="utf-8", newline="\n") as f:
    f.write("// t3dotm-wfc v48: bulk gap-sweep functions accepted by the filtered gap_sweep classification.\n")
    f.write("// Generated definitions come from the filtered1 scratch codegen (same TU image).\n")
    f.write('#include "t3dotm_pch.h"\n')
    f.write('#include "t3dotm_funcs.h"\n\n')
    for a in sorted(want):
        f.write(bodies[a].rstrip("\n") + "\n\n")

# Declarations
p = os.path.join(WFCGEN, "t3dotm_funcs.h")
s = open(p, encoding="utf-8", newline="").read()
add = "".join("DECLARE_REX_FUNC(sub_%08X);\n" % a for a in sorted(want))
if not s.endswith("\n"):
    s += "\n"
open(p, "w", encoding="utf-8", newline="").write(s + add)

# Mappings before sentinel
p = os.path.join(WFCGEN, "t3dotm_init.cpp")
s = open(p, encoding="utf-8", newline="").read()
needle = "\t{ 0, nullptr }\n};"
assert s.count(needle) == 1, s.count(needle)
add = "".join("\t{ 0x%08X, sub_%08X },\n" % (a, a) for a in sorted(want))
s = s.replace(needle, add + needle)
open(p, "w", encoding="utf-8", newline="").write(s)

# Registrations before closing brace
p = os.path.join(WFCGEN, "t3dotm_register.cpp")
s = open(p, encoding="utf-8", newline="").read()
idx = s.rfind("\n}\n")
assert idx >= 0
add = "".join("\n  registrar->SetFunction(0x%08X, sub_%08X);" % (a, a) for a in sorted(want))
s = s[:idx] + add + s[idx:]
open(p, "w", encoding="utf-8", newline="").write(s)

# sources.cmake
p = os.path.join(WFCGEN, "sources.cmake")
s = open(p, encoding="utf-8", newline="").read()
idx = s.rfind("\n)")
assert idx >= 0
s = s[:idx] + "\n    ${CMAKE_CURRENT_LIST_DIR}/t3dotm_recomp.extra.cpp" + s[idx:]
open(p, "w", encoding="utf-8", newline="").write(s)

print("wrote extra", extra_path, os.path.getsize(extra_path), "bytes")
