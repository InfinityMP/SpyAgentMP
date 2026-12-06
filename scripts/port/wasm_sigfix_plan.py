#!/usr/bin/env python3
"""
Plan forward declarations for wasm-ld "function signature mismatch" warnings.

Why: C code that calls a function with no prototype in scope (an implicit
declaration, or an old-style `f()` declaration) is compiled against a guessed
signature - int return, default-promoted arguments. x86 tolerates the
difference; wasm-ld cannot, and replaces every such call with a stub that traps
("RuntimeError: unreachable") when reached.

This reads the link log, asks llvm-nm which object really DEFINES each symbol
(its signature is the true one) and, for every other object involved, plans a
declaration with the wasm-level types (i32 -> int, i64 -> long long,
f32 -> float, f64 -> double). Pointer parameters become int: wasm32 passes
both as i32, and the browser build downgrades int-conversion to a warning.

Usage (inside the Emscripten container, from the repo root):
    python3 scripts/port/wasm_sigfix_plan.py build-web.log build_web > plan.json
Apply with scripts/port/wasm_sigfix_apply.py.
"""
import json
import os
import re
import subprocess
import sys

WASM_TO_C = {"i32": "int", "i64": "long long", "f32": "float", "f64": "double", "void": "void"}
OBJ_PREFIX = "CMakeFiles/ge.dir/"


def parse_sig(s):
    m = re.match(r"\((.*)\)\s*->\s*(\S+)", s.strip())
    params = [p.strip() for p in m.group(1).split(",") if p.strip()]
    return params, m.group(2)


# libc functions whose wasm form does not spell their C prototype (variadics
# lower to (format, va_list pointer); string parameters read better typed)
LIBC_PROTOTYPES = {
    "printf": "int printf(const char *, ...);",
    "sprintf": "int sprintf(char *, const char *, ...);",
    "snprintf": "int snprintf(char *, unsigned long, const char *, ...);",
    "fprintf": "int fprintf(void *, const char *, ...);",
    "atof": "double atof(const char *);",
}


def c_decl(name, sig):
    if name in LIBC_PROTOTYPES:
        return LIBC_PROTOTYPES[name]
    params, ret = sig
    plist = ", ".join(WASM_TO_C[p] for p in params) if params else "void"
    return f"{WASM_TO_C[ret]} {name}({plist});"


def is_archive_member(obj):
    return ".a(" in obj


def src_of(obj):
    src = obj[len(OBJ_PREFIX):] if obj.startswith(OBJ_PREFIX) else obj
    return src[:-2] if src.endswith(".o") else src


def defines_in_source(src, name):
    """A top-level definition: `type name(params)` not ending in ';', at the
    start of a line (decomp style), followed by '{' on that or a later line."""
    try:
        text = open(src, encoding="utf-8", errors="replace").read()
    except OSError:
        return False
    pat = re.compile(r"^(?!\s|#|extern\b|typedef\b|return\b)[^;=()]*\b" + re.escape(name) +
                     r"\s*\([^;]*?\)\s*(\{|\n\s*\{|\n(?:[^;{}\n]*\n)*?\s*\{)", re.M)
    return pat.search(text) is not None


def defines(nm, build, obj, name):
    if is_archive_member(obj):
        return None  # decided by elimination (libc/SDL)
    r = subprocess.run([nm, "--defined-only", os.path.join(build, obj)], capture_output=True, text=True)
    if r.returncode == 0:
        return any(line.split()[-1] == name for line in r.stdout.splitlines() if line.strip())
    return defines_in_source(src_of(obj), name)  # llvm-nm crashes on some objects


def main():
    log, build = sys.argv[1], sys.argv[2]
    nm = os.environ.get("LLVM_NM", "/emsdk/upstream/bin/llvm-nm")
    text = open(log, encoding="utf-8", errors="replace").read()
    blocks = re.findall(
        r"function signature mismatch: (\S+)\n>>> defined as (.+?) in (\S+)\n>>> defined as (.+?) in (\S+)", text)
    plan, unresolved, external_callers = {}, [], []
    seen = set()  # (source, name): wasm-ld prints one warning per mismatching caller
    for name, s1, o1, s2, o2 in blocks:
        objs = [(parse_sig(s1), o1), (parse_sig(s2), o2)]
        verdict = [defines(nm, build, o, name) for _, o in objs]
        if verdict.count(True) == 1:
            definer = objs[verdict.index(True)]
        elif verdict.count(True) == 0 and verdict.count(None) == 1:
            definer = objs[verdict.index(None)]  # the library defines it (libc/SDL)
        else:
            unresolved.append({"name": name, "candidates": [o for _, o in objs]})
            continue
        true_sig, def_obj = definer
        for _, obj in objs:
            if obj == def_obj:
                continue
            if is_archive_member(obj):
                # a library calls a symbol the game also defines: a
                # declaration cannot fix that, the game symbol needs a rename
                external_callers.append({"name": name, "caller": obj, "defined_in": def_obj})
                continue
            src = src_of(obj)
            if (src, name) in seen:
                continue
            seen.add((src, name))
            plan.setdefault(src, []).append({"name": name, "decl": c_decl(name, true_sig),
                                             "defined_in": src_of(def_obj)})
    json.dump({"plan": plan, "unresolved": unresolved, "external_callers": external_callers},
              sys.stdout, indent=1, sort_keys=True)


if __name__ == "__main__":
    main()
