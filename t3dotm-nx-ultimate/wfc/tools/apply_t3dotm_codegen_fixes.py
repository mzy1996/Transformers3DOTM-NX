#!/usr/bin/env python3
"""Reapply the old WFC generated-code fixes after a fresh codegen.

The new base SDK's recompiler still has the same two codegen bugs that old WFC
patched by hand, and it omits the same gap-sweep/linker-thunk functions.  This
script copies only those known fixes from the old WFC generated tree; it does
not overwrite the rest of the new base's generated code.

Run after every codegen, before building:

    python wfc/tools/apply_t3dotm_codegen_fixes.py

Then run apply_t3dotm_trainer.py (trainer checks are a separate patch).
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
GEN = os.path.normpath(os.path.join(HERE, "..", "generated"))
DEFAULT_OLD = os.path.normpath(
    os.path.join(HERE, "..", "..", "..", "t3dotm-wfc", "generated"))

# Functions old WFC added by hand because the recompiler omitted them.
MANUAL_FUNCTIONS = [
    "sub_8267DF38",  # v46: copies two floats through out pointers
    "sub_831F6C48",  # v41: countdown helper
    "sub_82E85B20",  # v31: virtual thunk (object+104)
    "sub_82635588",  # v47: bitset accessor
    "sub_82A79800",  # v37: top-bit accessor
    "sub_831736D0",  # v38: bool adapter thunk
]


def read(path):
    return open(path, encoding="utf-8").read()


def write(path, text):
    open(path, "w", encoding="utf-8", newline="\n").write(text)


def all_generated_cpp(gen, include_extra=True):
    for fn in sorted(os.listdir(gen)):
        if not (fn.startswith("t3dotm_recomp.") and fn.endswith(".cpp")):
            continue
        if not include_extra and fn == "t3dotm_recomp.extra.cpp":
            continue
        yield os.path.join(gen, fn)


def function_block(text, name):
    m = re.search(r"DEFINE_REX_FUNC\(" + re.escape(name) + r"\)\s*\{", text)
    if not m:
        return None
    end = text.find("\nDEFINE_REX_FUNC(", m.start() + 1)
    if end < 0:
        end = len(text)
    block = text[m.start():end]
    # Trim at the function's closing brace, keeping a trailing newline.
    brace = block.rfind("\n}")
    if brace >= 0:
        block = block[:brace + 2]
    return block.rstrip("\n") + "\n"


def find_function_in_tree(gen, name, exclude_extra=True):
    for path in all_generated_cpp(gen, include_extra=not exclude_extra):
        text = read(path)
        if ("DEFINE_REX_FUNC(" + name + ")") not in text:
            continue
        return path, function_block(text, name)
    return None, None


def extract_old_extra(old_gen):
    path = os.path.join(old_gen, "t3dotm_recomp.extra.cpp")
    text = read(path)
    blocks = {}
    for m in re.finditer(r"DEFINE_REX_FUNC\((sub_[0-9A-Fa-f]+)\)", text):
        name = m.group(1)
        block = function_block(text, name)
        if block:
            blocks[name] = block
    return blocks


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--old-generated", default=DEFAULT_OLD)
    args = ap.parse_args()
    old_gen = args.old_generated
    if not os.path.isdir(old_gen):
        raise SystemExit("old WFC generated dir not found: " + old_gen)

    # ---- v29: keep the local branch inside sub_830E8E48 -------------------
    v29_fixed = False
    for path in all_generated_cpp(GEN, include_extra=False):
        text = read(path)
        if "DEFINE_REX_FUNC(sub_830E8E48)" not in text:
            continue
        bad = (
            "\tif (!ctx.cr6.eq) {\n"
            "\t\tsub_830E8EC8(ctx, base);\n"
            "\t\treturn;\n"
            "\t}\n"
        )
        good = (
            "\t// t3dotm-wfc v29: this target is inside the same function. The generator split it out as a\n"
            "\t// separate function and returned without restoring r25-r31 (the +252 on r29 escaped into\n"
            "\t// sub_830E8F10, making the FString loop jump from i=1 to i=253 with a garbage source).\n"
            "\t// Stay in the function so the normal epilogue restores the saved registers.\n"
            "\tif (!ctx.cr6.eq) goto loc_830E8EC8;\n"
        )
        if bad in text:
            text = text.replace(bad, good, 1)
            write(path, text)
            v29_fixed = True
        elif good in text:
            pass
        else:
            print("WARNING: v29 target block not found in", os.path.relpath(path, GEN))
    if v29_fixed:
        print("patched v29 branch in sub_830E8E48")

    # ---- v45: restore the reconstructed allocator function ----------------
    v45_fixed = False
    for path in all_generated_cpp(GEN, include_extra=False):
        text = read(path)
        if "DEFINE_REX_FUNC(sub_832C5420)" not in text:
            continue
        if "loc_832C54F0" in function_block(text, "sub_832C5420"):
            break
        old_path, old_block = find_function_in_tree(old_gen, "sub_832C5420")
        if not old_block:
            raise SystemExit("v45 source function not found in old generated tree")
        new_block = function_block(text, "sub_832C5420")
        if not new_block:
            raise SystemExit("v45 target function not found")
        text = text.replace(new_block, old_block, 1)
        write(path, text)
        v45_fixed = True
        break
    if v45_fixed:
        print("patched v45 allocator function sub_832C5420")

    # ---- missing gap-sweep + manual functions -----------------------------
    extra_blocks = extract_old_extra(old_gen)
    for name in MANUAL_FUNCTIONS:
        if name in extra_blocks:
            continue
        old_path, block = find_function_in_tree(old_gen, name)
        if not block:
            raise SystemExit("manual function not found in old generated tree: " + name)
        extra_blocks[name] = block

    existing = set()
    for path in all_generated_cpp(GEN, include_extra=False):
        existing.update(re.findall(r"DEFINE_REX_FUNC\((sub_[0-9A-Fa-f]+)\)", read(path)))
    missing = sorted(set(extra_blocks) - existing)
    print("old gap/manual functions:", len(extra_blocks), "already present:", len(extra_blocks) - len(missing),
          "missing:", len(missing))

    if missing:
        extra_path = os.path.join(GEN, "t3dotm_recomp.extra.cpp")
        with open(extra_path, "w", encoding="utf-8", newline="\n") as f:
            f.write("// t3dotm-wfc v48: gap-sweep functions and manual codegen fixes.\n")
            f.write("// Restored by apply_t3dotm_codegen_fixes.py from the old WFC generated tree.\n")
            f.write('#include "t3dotm_pch.h"\n')
            f.write('#include "t3dotm_funcs.h"\n\n')
            for name in missing:
                f.write(extra_blocks[name].rstrip("\n") + "\n\n")
        print("wrote", os.path.relpath(extra_path, GEN), "with", len(missing), "functions")

        # Declarations.
        p = os.path.join(GEN, "t3dotm_funcs.h")
        s = read(p)
        add = "".join("DECLARE_REX_FUNC(%s);\n" % n for n in missing if
                      ("DECLARE_REX_FUNC(%s);" % n) not in s)
        if add:
            if not s.endswith("\n"):
                s += "\n"
            write(p, s + add)

        # Address -> function table.
        p = os.path.join(GEN, "t3dotm_init.cpp")
        s = read(p)
        add = "".join("\t{ 0x%08X, %s },\n" % (int(n[4:], 16), n) for n in missing
                      if ("{ 0x%08X, %s }" % (int(n[4:], 16), n)) not in s)
        if add:
            needle = "\t{ 0, nullptr }\n};"
            if s.count(needle) != 1:
                raise SystemExit("init sentinel count != 1: %d" % s.count(needle))
            write(p, s.replace(needle, add + needle))

        # Registrar calls.
        p = os.path.join(GEN, "t3dotm_register.cpp")
        s = read(p)
        add = "".join("  registrar->SetFunction(0x%08X, %s);\n" % (int(n[4:], 16), n)
                      for n in missing
                      if ("registrar->SetFunction(0x%08X, %s);" % (int(n[4:], 16), n)) not in s)
        if add:
            idx = s.rfind("\n}")
            if idx < 0:
                raise SystemExit("register closing brace not found")
            write(p, s[:idx] + "\n" + add + s[idx:])

        # CMake source list.
        p = os.path.join(GEN, "sources.cmake")
        s = read(p)
        if "t3dotm_recomp.extra.cpp" not in s:
            idx = s.rfind("\n)")
            if idx < 0:
                raise SystemExit("sources.cmake closing paren not found")
            s = s[:idx] + "\n    ${CMAKE_CURRENT_LIST_DIR}/t3dotm_recomp.extra.cpp" + s[idx:]
            write(p, s)
    else:
        print("gap-sweep/manual functions already present")

    if not v29_fixed and not v45_fixed and not missing:
        print("codegen fixes already present")


if __name__ == "__main__":
    main()
