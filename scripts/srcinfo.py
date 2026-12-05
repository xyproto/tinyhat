#!/usr/bin/env python3
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import importpkg

TOP = importpkg.TOP
MAKEP = importpkg.MAKEP


def stale(d):
    info = os.path.join(d, ".SRCINFO")
    if not os.path.exists(info):
        return True
    t = os.path.getmtime(info)
    if os.path.getmtime(MAKEP) > t:
        return True
    return any(os.path.getmtime(os.path.join(d, f)) > t
               for f in os.listdir(d) if f != ".SRCINFO" and os.path.exists(os.path.join(d, f)))


def refresh(d):
    try:
        with open(os.path.join(d, ".SRCINFO")) as f:
            old = f.read()
    except FileNotFoundError:
        old = None
    try:
        new = importpkg.srcinfo(d)
    except subprocess.CalledProcessError as e:
        return d, f"failed: {e.stderr.strip().splitlines()[-1] if e.stderr.strip() else e}"
    return d, "unchanged" if new == old else "updated"


def main():
    dirs = sys.argv[1:] or [os.path.join(TOP, "packages", base)
                            for base in sorted(os.listdir(os.path.join(TOP, "packages")))]
    todo = [d.rstrip("/") for d in dirs
            if os.path.isfile(os.path.join(d, "TINYBUILD")) and (sys.argv[1:] or stale(d))]
    failed = False
    with ThreadPoolExecutor(os.cpu_count()) as ex:
        for d, result in ex.map(refresh, todo):
            if result != "unchanged":
                print(f"srcinfo.py: {os.path.relpath(d, TOP)}: {result}")
            failed |= result.startswith("failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
