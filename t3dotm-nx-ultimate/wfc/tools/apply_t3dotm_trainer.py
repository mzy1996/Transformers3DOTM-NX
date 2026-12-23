#!/usr/bin/env python3
"""Reapply the T3DOTM trainer injections after code generation.

The WFC trainer is not only a menu: the old generated code had three injected
guest-code checks.  A fresh codegen (new base SDK) does not contain them.
Run this script after every codegen before building the Switch target.

    python wfc/tools/apply_t3dotm_trainer.py [--check]

Patches:
  sub_827FD6C0  No Reload  -> skip the final stw at 0x827FD73C
  sub_827FD6C0  Inf Nands  -> skip the stw at 0x827FD768
  sub_82ECD4A0  God Mode   -> clamp the health value written at 0x82ECD4D4
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
GEN = os.path.normpath(os.path.join(HERE, "..", "generated"))
INCLUDE = '#include "../switch/trainer_state.h"\n'

GOD_MODE_OLD = (
    "\t// fsubs f13,f0,f31\n"
    "\tctx.f13.f64 = double(float(ctx.f0.f64 - ctx.f31.f64));\n"
    "\t// stfs f13,812(r31)\n"
    "\ttemp.f32 = float(ctx.f13.f64);\n"
    "\tREX_STORE_U32(ctx.r31.u32 + 812, temp.u32);\n"
)

GOD_MODE_NEW = (
    "\t// fsubs f13,f0,f31\n"
    "\tctx.f13.f64 = double(float(ctx.f0.f64 - ctx.f31.f64));\n"
    "\t// t3dotm-wfc: trainer TU1 (Trainer.xex), equivalente inline de la parte de\n"
    "\t// God Mode del hook 0x82ECD4C8 (callback sub_910251C0) en el punto del stfs\n"
    "\t// original 0x82ECD4D4. Instant Kill (+8) se retiro del menu del port.\n"
    "\t//  - God Mode (flag +4): si r7 == 0 y el resultado del fsubs, ya redondeado a\n"
    "\t//    float32 como lo dejaria el stfs del hook, esta en [10.0, 100.0] -> 100.0f.\n"
    "\t// Las comparaciones son en doble contra las constantes dobles de 0x910234E0\n"
    "\t// (10.0 y 100.0), igual que el fcmpu del hook; el stfs de 0x910234F0 vale 100.0f.\n"
    "\t{\n"
    "\t\tfloat salud = float(ctx.f13.f64);\n"
    "\t\tif (T3dotmTrainerCheatActivo(kT3dotmTrainerGodMode) && ctx.r7.u32 == 0 &&\n"
    "\t\t    !(salud < 10.0) && !(salud > 100.0)) {\n"
    "\t\t\tsalud = 100.0f;\n"
    "\t\t}\n"
    "\t\tctx.f13.f64 = double(salud);\n"
    "\t\ttemp.f32 = salud;\n"
    "\t}\n"
    "\t// stfs f13,812(r31)\n"
    "\tREX_STORE_U32(ctx.r31.u32 + 812, temp.u32);\n"
)

NO_RELOAD_OLD = (
    "loc_827FD73C:\n"
    "\t// stw r11,664(r31)\n"
    "\tREX_STORE_U32(ctx.r31.u32 + 664, ctx.r11.u32);\n"
)

NO_RELOAD_NEW = (
    "loc_827FD73C:\n"
    "\t// stw r11,664(r31)\n"
    "\t// t3dotm-wfc: No Reload = NOP del trainer en 0x827FD73C. Solo se omite esta\n"
    "\t// escritura (el stw de 0x827FD724, que fija 0 si el resultado es negativo, sigue igual).\n"
    "\tif (!T3dotmTrainerCheatActivo(kT3dotmTrainerNoReload)) {\n"
    "\t\tREX_STORE_U32(ctx.r31.u32 + 664, ctx.r11.u32);\n"
    "\t}\n"
)

INF_NANDS_OLD = (
    "\t// stw r5,668(r31)\n"
    "\tREX_STORE_U32(ctx.r31.u32 + 668, ctx.r5.u32);\n"
    "loc_827FD76C:\n"
)

INF_NANDS_NEW = (
    "\t// stw r5,668(r31)\n"
    "\t// t3dotm-wfc: Inf Nands = NOP del trainer en 0x827FD768. Sin esta escritura el\n"
    "\t// contador de 668(r31) no baja.\n"
    "\tif (!T3dotmTrainerCheatActivo(kT3dotmTrainerInfNands)) {\n"
    "\t\tREX_STORE_U32(ctx.r31.u32 + 668, ctx.r5.u32);\n"
    "\t}\n"
    "loc_827FD76C:\n"
)


def function_span(text, name):
    start = text.find("DEFINE_REX_FUNC(" + name + ")")
    if start < 0:
        raise RuntimeError("function not found: " + name)
    end = text.find("\nDEFINE_REX_FUNC(", start + 1)
    return start, (len(text) if end < 0 else end)


def add_include(text):
    if INCLUDE in text:
        return text
    lines = text.splitlines(keepends=True)
    for i, line in enumerate(lines):
        if line.startswith('#include "t3dotm_funcs.'):
            lines.insert(i + 1, INCLUDE)
            return "".join(lines)
    raise RuntimeError("t3dotm_funcs include not found")


def patch_function(text, name, replacements):
    start, end = function_span(text, name)
    body = text[start:end]
    for old, new in replacements:
        if new in body:
            continue
        if old not in body:
            raise RuntimeError("target not found in " + name + ": " + old.splitlines()[0])
        body = body.replace(old, new, 1)
    return text[:start] + body + text[end:]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true", help="only check whether patches are present")
    args = ap.parse_args()

    files = [os.path.join(GEN, n) for n in os.listdir(GEN)
             if n.startswith("t3dotm_recomp.") and n.endswith(".cpp")]
    targets = {}
    for path in files:
        text = open(path, encoding="utf-8").read()
        for name in ("sub_827FD6C0", "sub_82ECD4A0"):
            if ("DEFINE_REX_FUNC(" + name + ")") in text:
                targets.setdefault(name, []).append(path)

    for name, paths in targets.items():
        if len(paths) != 1:
            raise RuntimeError("expected one generated file for %s, found %r" % (name, paths))

    changed = 0
    for path in sorted(set(sum(targets.values(), []))):
        text = open(path, encoding="utf-8").read()
        new = add_include(text)
        if "sub_827FD6C0" in new:
            new = patch_function(new, "sub_827FD6C0", [(NO_RELOAD_OLD, NO_RELOAD_NEW),
                                                        (INF_NANDS_OLD, INF_NANDS_NEW)])
        if "sub_82ECD4A0" in new:
            new = patch_function(new, "sub_82ECD4A0", [(GOD_MODE_OLD, GOD_MODE_NEW)])
        if new != text:
            if args.check:
                raise SystemExit("trainer patches are NOT applied in " + path)
            open(path, "w", encoding="utf-8", newline="\n").write(new)
            changed += 1
            print("patched", os.path.relpath(path, GEN))
        elif args.check:
            print("ok", os.path.relpath(path, GEN))
    if args.check and changed == 0:
        print("trainer patches present")
    if changed == 0 and not args.check:
        print("trainer patches already present")


if __name__ == "__main__":
    main()
