#!/usr/bin/env python3
"""Check the libraries of a root file system: every ELF file finds the libraries it needs, and, for the images that
use prebuilt packages (x86_64 and aarch64), the libraries we build have the major versions that those packages need.

usage: libcheck.py ROOT LOCK ARCH"""
import glob
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pkg

LIBDIRS = ["usr/lib", "usr/lib32", "usr/lib/systemd"]
PREBUILT = {"x86_64", "aarch64"}


def elf_header(path, size=64):
    try:
        with open(path, "rb") as f:
            head = f.read(size)
    except OSError:
        return None
    return head if len(head) >= 20 and head[:4] == b"\x7fELF" else None


def machine_of(root, path):
    for _ in range(40):
        if not os.path.islink(path):
            break
        target = os.readlink(path)
        path = os.path.join(root, target.lstrip("/")) if target.startswith("/") else os.path.join(os.path.dirname(path), target)
    head = elf_header(path)
    return struct.unpack_from("<H", head, 18)[0] if head else None


def dyninfo(path):
    head = elf_header(path)
    if head is None or head[5] != 1:
        return None
    with open(path, "rb") as f:
        data = f.read()
    wide = data[4] == 2
    machine, = struct.unpack_from("<H", data, 18)
    if wide:
        e_phoff, = struct.unpack_from("<Q", data, 32)
        e_phentsize, e_phnum = struct.unpack_from("<HH", data, 54)
    else:
        e_phoff, = struct.unpack_from("<I", data, 28)
        e_phentsize, e_phnum = struct.unpack_from("<HH", data, 42)
    loads, dyn = [], None
    for i in range(e_phnum):
        o = e_phoff + i * e_phentsize
        if wide:
            p_type, = struct.unpack_from("<I", data, o)
            p_offset, p_vaddr, _, p_filesz = struct.unpack_from("<QQQQ", data, o + 8)
        else:
            p_type, p_offset, p_vaddr, _, p_filesz = struct.unpack_from("<IIIII", data, o)
        if p_type == 1:
            loads.append((p_vaddr, p_offset, p_filesz))
        elif p_type == 2:
            dyn = (p_offset, p_filesz)
    if not dyn:
        return machine, [], []
    entry, fmt = (16, "<qQ") if wide else (8, "<iI")
    needed, runpath, strtab = [], [], None
    for i in range(0, dyn[1], entry):
        tag, val = struct.unpack_from(fmt, data, dyn[0] + i)
        if tag == 0:
            break
        if tag == 1:
            needed.append(val)
        elif tag in (15, 29):
            runpath.append(val)
        elif tag == 5:
            strtab = next((val - va + of for va, of, sz in loads if va <= val < va + sz), None)
    if strtab is None:
        return machine, [], []

    def s(o):
        return data[strtab + o:data.index(b"\0", strtab + o)].decode()

    return machine, [s(n) for n in needed], [p for r in runpath for p in s(r).split(":")]


def missing_libraries(root):
    have = {}
    for d in LIBDIRS:
        if os.path.isdir(os.path.join(root, d)):
            for fn in os.listdir(os.path.join(root, d)):
                machine = machine_of(root, os.path.join(root, d, fn))
                if machine is not None:
                    have.setdefault(machine, set()).add(fn)
    missing = {}
    for dirpath, dirnames, files in os.walk(root):
        if os.path.relpath(dirpath, root) == "usr/lib":
            dirnames[:] = [d for d in dirnames if d not in ("firmware", "alpine")]
        for fn in files:
            path = os.path.join(dirpath, fn)
            if os.path.islink(path) or not os.path.isfile(path):
                continue
            try:
                info = dyninfo(path)
            except (OSError, struct.error, ValueError, IndexError):
                continue
            if not info:
                continue
            machine, needed, runpath = info
            rel = os.path.relpath(path, root)
            here = os.path.dirname(rel)
            dirs = [p.replace("$ORIGIN", "/" + here).lstrip("/") for p in runpath] + [here]
            for lib in needed:
                if lib in have.get(machine, ()) or any(os.path.exists(os.path.join(root, d, lib)) for d in dirs):
                    continue
                missing.setdefault(lib, []).append(rel)
    return [f"missing {lib}: {' '.join(sorted(users)[:6])}{' ...' if len(users) > 6 else ''}"
            for lib, users in sorted(missing.items())]


def other_sonames(root, lockfile, arch):
    index = pkg.arch_db(arch)[0]
    needed = {d for e in index.values() for d in e.get("depends", [])}
    dirs = [os.path.join(root, d) for d in ("usr/lib", "usr/lib32")]
    out = []
    for p in pkg.read_lock(lockfile):
        theirs = index.get(p["name"]) if p["repo"] == "tinyhat" else None
        for pv in theirs.get("provides_full", []) if theirs else []:
            m = re.fullmatch(r"(lib[^=]+\.so)=(\d+)-(32|64)", pv)
            if not m or m.group(1) not in needed:
                continue
            lib = f"{m.group(1)}.{m.group(2)}"
            if any(os.path.lexists(os.path.join(d, lib)) for d in dirs):
                continue
            ours = sorted({os.path.basename(f) for d in dirs for f in glob.glob(os.path.join(d, m.group(1) + ".[0-9]*"))
                           if re.fullmatch(re.escape(m.group(1)) + r"\.\d+", os.path.basename(f))})
            if ours:
                out.append(f"{p['name']}: the image has {', '.join(ours)}, but programs built against the prebuilt "
                           f"{p['name']} {theirs['version']} need {lib}")
    return out


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__.splitlines()[-1])
    root, lockfile, arch = sys.argv[1:4]
    problems = missing_libraries(root)
    if arch in PREBUILT:
        problems += other_sonames(root, lockfile, arch)
    if problems:
        sys.exit("libcheck.py:\n  " + "\n  ".join(problems))


if __name__ == "__main__":
    main()
