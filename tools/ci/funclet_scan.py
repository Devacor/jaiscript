#!/usr/bin/env python3
"""Flag x64 MSVC exception funclets that read a nonvolatile register before writing it.

    python tools/ci/funclet_scan.py build-rel/source                 # every .obj under the directories and files named
    python tools/ci/funclet_scan.py --dumpbin <path> -j 6 <obj|dir>...
    python tools/ci/funclet_scan.py --selftest

A catch, cleanup or filter funclet is entered with only the parent's establisher frame (rdx): every value it reads of the
parent's must come through that frame. MSVC 19.52.37029 (toolset 14.52.37025) rebuilds a range-for's element inside a catch
funclet through the parent's register instead (`for (const char* p : names) try { ... } catch (...) { use(p); }` reads p as
`mov rdx,[rbx]`), and the register holds whatever the EH runtime left there. 14.29 reads the frame slot. The bug sits in the
catching function's own code, whatever was thrown, so it is checked in the objects: an object built with /GL holds no machine
code and is skipped. Run from a Visual Studio developer prompt (dumpbin on PATH) or pass --dumpbin. Exit 1 when a funclet reads
a nonvolatile register it has not written.
"""

import argparse
import concurrent.futures
import pathlib
import re
import shutil
import subprocess
import sys

NONVOLATILE = {}
for full, names in {
    "rbx": ["rbx", "ebx", "bx", "bl", "bh"],
    "rbp": ["rbp", "ebp", "bp", "bpl"],
    "rsi": ["rsi", "esi", "si", "sil"],
    "rdi": ["rdi", "edi", "di", "dil"],
}.items():
    for name in names:
        NONVOLATILE[name] = full
for number in range(12, 16):
    for suffix in ("", "d", "w", "b"):
        NONVOLATILE[f"r{number}{suffix}"] = f"r{number}"
for number in range(6, 16):
    NONVOLATILE[f"xmm{number}"] = f"xmm{number}"
    NONVOLATILE[f"ymm{number}"] = f"xmm{number}"

# A destination these write without reading it
WRITES_DESTINATION = {
    "mov", "movzx", "movsx", "movsxd", "lea", "movaps", "movups", "movapd", "movupd", "movdqa", "movdqu", "movq", "movd",
    "vmovaps", "vmovups", "vmovdqa", "vmovdqu",
}
ZEROING = {"xor", "sub", "sbb", "pxor", "xorps", "xorpd", "vxorps", "vpxor"}
FUNCLET = re.compile(r"[$@](catch|dtor|filt|fin)\$\d+")
INSTRUCTION = re.compile(r"^\s+[0-9A-F]{8,16}:\s+(?:[0-9A-F]{2} )+\s*(\S+)\s*(.*)$")
REGISTER = re.compile(r"\b([a-z][a-z0-9]{1,4})\b")
OWN_FRAME_SAVE = re.compile(r"\[rsp[+\]]")


def operands_of(text):
    result = []
    depth = 0
    current = ""
    for ch in text:
        depth += (ch == "[") - (ch == "]")
        if ch == "," and depth == 0:
            result.append(current.strip())
            current = ""
        else:
            current += ch
    if current.strip():
        result.append(current.strip())
    return result


def registers_in(text):
    return [NONVOLATILE[m] for m in REGISTER.findall(text) if m in NONVOLATILE]


def reads_and_writes(mnemonic, operands):
    if mnemonic == "push" or not operands:
        return [], []   # a push is the prologue saving the register
    if mnemonic == "pop":
        return [], registers_in(operands[0])
    destination, sources = operands[0], operands[1:]
    if "[" in destination:
        stored = [r for s in sources for r in registers_in(s)]
        if OWN_FRAME_SAVE.search(destination) and mnemonic.startswith(("mov", "vmov")):
            stored = []   # the prologue saving the register to the funclet's own frame
        return registers_in(destination) + stored, []
    if mnemonic in ZEROING and sources == [destination]:
        return [], registers_in(destination)
    reads = [r for s in sources for r in registers_in(s)]
    written = registers_in(destination)
    if mnemonic in WRITES_DESTINATION or mnemonic.startswith(("set", "cvt")):
        return reads, written
    return reads + written, written


def scan(lines):
    """(funclet, register, instruction) for each funclet's first read of each nonvolatile register it has not written."""
    result = []
    funclet = None
    written = set()
    reported = set()
    for line in lines:
        line = line.rstrip("\r\n")
        if line and not line[0].isspace() and line.endswith(":"):
            label = line[:-1]
            if label.startswith(("__catch$", "$")):
                continue   # a label inside the funclet
            funclet = label if FUNCLET.search(label) else None
            written = set()
            reported = set()
            continue
        if funclet is None:
            continue
        match = INSTRUCTION.match(line)
        if not match:
            continue
        reads, writes = reads_and_writes(match.group(1), operands_of(match.group(2).strip()))
        for register in reads:
            if register not in written and register not in reported:
                reported.add(register)
                result.append((funclet, register, line.strip()))
        written.update(writes)
    return result


def readable_name(label):
    demangled = re.search(r"\((.*)\)$", label)
    return demangled.group(1) if demangled else label


def scan_object(dumpbin, path):
    with subprocess.Popen([dumpbin, "-nologo", "-disasm", str(path)], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                          text=True, encoding="utf-8", errors="replace") as process:
        return path, scan(process.stdout)


def objects_under(paths):
    for path in map(pathlib.Path, paths):
        if path.is_dir():
            yield from sorted(path.rglob("*.obj"))
        else:
            yield path


SELFTEST_BROKEN = """\
main$catch$12:
  0000000000000000: 48 89 54 24 10     mov         qword ptr [rsp+10h],rdx
  0000000000000005: 55                 push        rbp
  0000000000000006: 48 83 EC 20        sub         rsp,20h
  000000000000000A: 48 8B EA           mov         rbp,rdx
__catch$main$0:
  000000000000000D: 48 8B 4D 48        mov         rcx,qword ptr [rbp+48h]
  0000000000000011: 48 8B 01           mov         rax,qword ptr [rcx]
  0000000000000014: FF 50 08           call        qword ptr [rax+8]
  0000000000000017: 4C 8B C8           mov         r9,rax
  000000000000001A: 48 8B 13           mov         rdx,qword ptr [rbx]
  000000000000001D: 4C 8B C2           mov         r8,rdx
  000000000000002C: 33 F6              xor         esi,esi
  000000000000002E: 48 89 74 24 08     mov         qword ptr [rsp+8],rdi
  000000000000003B: 5D                 pop         rbp
  000000000000003C: C3                 ret
"""


def selftest():
    hits = scan(SELFTEST_BROKEN.splitlines())
    assert [(h[0], h[1]) for h in hits] == [("main$catch$12", "rbx")], hits
    framed = SELFTEST_BROKEN.replace("qword ptr [rbx]", "qword ptr [rbp+30h]")
    assert scan(framed.splitlines()) == [], "a frame-slot read, a zeroing xor and a prologue save are not reads"
    outside = SELFTEST_BROKEN.replace("main$catch$12:", "main:")
    assert scan(outside.splitlines()) == [], "only funclets are scanned"
    print("funclet_scan selftest: ok")
    return 0


def main():
    parser = argparse.ArgumentParser(description="Flag MSVC x64 funclets that read a parent register.")
    parser.add_argument("paths", nargs="*", help="object files, or directories searched for *.obj")
    parser.add_argument("--dumpbin", help="dumpbin.exe (default: the one on PATH)")
    parser.add_argument("-j", type=int, default=6, help="objects disassembled at once (default 6)")
    parser.add_argument("--selftest", action="store_true")
    args = parser.parse_args()
    if args.selftest:
        return selftest()
    dumpbin = args.dumpbin or shutil.which("dumpbin")
    if not dumpbin:
        sys.exit("funclet_scan: no dumpbin on PATH: run from a Visual Studio developer prompt or pass --dumpbin")
    objects = list(objects_under(args.paths))
    hits = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.j)) as pool:
        for path, found in pool.map(lambda o: scan_object(dumpbin, o), objects):
            for funclet, register, instruction in found:
                hits += 1
                print(f"{path}\n    {readable_name(funclet)}\n    reads {register}: {instruction}")
    print(f"funclet_scan: {len(objects)} objects, {hits} funclet read(s) of a register the funclet did not write", file=sys.stderr)
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
