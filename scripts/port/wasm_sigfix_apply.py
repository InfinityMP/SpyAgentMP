#!/usr/bin/env python3
"""
Apply a wasm_sigfix_plan.py plan: put a browser-only block of forward
declarations at the top of each calling file, so its calls are compiled
against the true signature (see wasm_sigfix_plan.py for why).

The block uses only int/float/double, so it needs no headers and goes before
the file's first line. It is wrapped in #ifdef __wasm__, leaving the desktop
builds untouched. Re-running merges new names into an existing block.

Usage: python scripts/port/wasm_sigfix_apply.py plan.json
"""
import json
import re
import sys

BEGIN = "/* wasm-sigfix: true signatures for calls made without a prototype"
END = "#endif /* wasm-sigfix */"
HEADER = (BEGIN + "\n * (scripts/port/wasm_sigfix_plan.py; wasm-ld traps on mismatches) */\n"
          "#ifdef __wasm__\n")


def apply(path, entries):
    with open(path, encoding="utf-8", errors="surrogateescape", newline="") as f:
        text = f.read()
    nl = "\r\n" if "\r\n" in text else "\n"
    decls = {}
    m = re.search(re.escape(BEGIN) + r".*?" + re.escape(END) + r"\r?\n", text, re.S)
    if m:
        for line in m.group(0).splitlines():
            dm = re.match(r"\w[\w ]*?\b(\w+)\((.*)\);", line.strip())
            if dm and not line.startswith("#"):
                decls[dm.group(1)] = line.strip()
        text = text[:m.start()] + text[m.end():]
    for e in entries:
        decls[e["name"]] = e["decl"]
    block = HEADER + "".join(decls[k] + "\n" for k in sorted(decls)) + END + "\n"
    with open(path, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
        f.write(block.replace("\n", nl) + text)
    return len(decls)


def main():
    data = json.load(open(sys.argv[1]))
    total = 0
    for path, entries in sorted(data["plan"].items()):
        n = apply(path, entries)
        total += len(entries)
        print(f"{path}: {n} declaration(s)")
    print(f"{total} call-site declarations in {len(data['plan'])} files")
    if data["unresolved"]:
        print("UNRESOLVED (no single defining object):")
        for u in data["unresolved"]:
            print("  ", u["name"], u["candidates"])
    for e in data.get("external_callers", []):
        print("LIBRARY CALLS A GAME SYMBOL (rename needed):", e["name"], e["caller"])


if __name__ == "__main__":
    main()
