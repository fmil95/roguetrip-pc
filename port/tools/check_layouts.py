#!/usr/bin/env python3
"""
Check, with MSVC, that the decomp's structs keep their PS1 layout.

A struct member in the decomp is named after its PS1 offset (unk5C), or has
it in a comment ("s16 speed; /* 0x5C */"), and padding gives the offsets it
lies between (u8 pad4[0x10 - 0x4]). MSVC lays some structs out differently
from the PS1's compiler (a bit-field of another type starts a new word), and
then code that indexes or copies them disagrees with the data. For every
header and source file this compiles an offsetof() for each such member.

usage: check_layouts.py <decomp dir> <port dir>
Run where cl.exe is on the PATH (a Visual Studio x86 prompt).
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

FLAGS = "/nologo /c /DPLATFORM_PC /DNON_MATCHING /permissive /Zc:strictStrings- /EHs-c- /w".split()


def strip(text):
    # keep the offsets that comments give
    text = re.sub(r"/\*(.*?)\*/", lambda m: (" @" + o[1] + " ") if (o := re.match(r"\s*0x([0-9A-Fa-f]+)\b", m[1]))
                  else " ", text, flags=re.S)
    return re.sub(r"//.*", "", text)


def structs(text):
    for m in re.finditer(r"typedef\s+struct\s*(\w*)\s*\{", text):
        depth, i = 1, m.end()
        while depth and i < len(text):
            depth += {"{": 1, "}": -1}.get(text[i], 0)
            i += 1
        name = re.match(r"\s*(\w+)\s*;", text[i:])
        if name:
            yield name[1], text[m.end():i - 1]


def members(body):
    """(member, PS1 offset) of the outermost level."""
    flat, depth = "", 0
    for c in body:
        depth += c == "{"
        if depth == 0:
            flat += c
        depth -= c == "}"
    # members of the anonymous unions are reached by the same names, but skip them
    for line in flat.split("\n"):
        if ":" in line or "(" in line:
            continue
        d = re.match(r"\s*(?:@([0-9A-Fa-f]+))?\s*[\w\s\*]*?\b(\w+)\s*((?:\[[^\]]*\]\s*)*)(?:,[^;]*)?;\s*(?:@([0-9A-Fa-f]+))?",
                     line)
        if not d:
            continue
        off = re.fullmatch(r"unk([0-9A-F]+)", d[2]) or re.fullmatch(r"pad([0-9A-F]+)", d[2])
        if d[1] or d[4]:
            yield d[2], int(d[1] or d[4], 16)
        elif off:
            yield d[2], int(off[1], 16)


def main():
    decomp, port = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    inc = [f"/I{port / 'include/game'}", f"/I{port / 'include'}", f"/I{decomp / 'include'}", f"/FI{port / 'include/rt_pc.h'}"]
    bad = count = 0
    done = set()
    with tempfile.TemporaryDirectory() as tmp:
        for f in [*sorted((decomp / "include").glob("*.h")), *sorted((decomp / "src").glob("*/*.[hc]*"))]:
            checks = []
            for name, body in structs(strip(f.read_text(encoding="latin-1"))):
                for mem, off in members(body):
                    if (f.parent.name, name, mem) not in done:
                        done.add((f.parent.name, name, mem))
                        checks.append((name, mem, off))
            if not checks:
                continue
            unit = Path(tmp) / "check.cpp"
            lines = [f'#include "{f}"', "#include <stddef.h>"]
            lines += [f"typedef char check{n}[offsetof({s}, {m}) == 0x{o:X} ? 1 : -1];" for n, (s, m, o) in enumerate(checks)]
            unit.write_text("\n".join(lines))
            r = subprocess.run(["cl", *FLAGS, *inc, f"/Fo{tmp}\\x.obj", str(unit)], capture_output=True, text=True,
                               cwd=f.parent)
            wrong = {}
            for m in re.finditer(r"check\.cpp\((\d+)[,\d]*\): (?:fatal )?error (C\d+)", r.stdout):
                wrong[int(m[1]) - 3] = m[2]
            other = [l for l in r.stdout.splitlines() if "error" in l and "check.cpp(" not in l]
            for l in other[:3]:
                print(l)
            count += len(checks)
            for n, code in sorted(wrong.items()):
                if 0 <= n < len(checks):
                    s, m, o = checks[n]
                    print(f"{f.relative_to(decomp)}: {s}.{m} is not at 0x{o:X}" + ("" if code == "C2118" else f" ({code})"))
                    bad += 1
    print(f"{count} members checked, {bad} out of place")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
