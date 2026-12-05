#!/usr/bin/env python3
"""Resolve the module+offset frames in a Box crash report.

Usage:
  scripts/symbolize-crash.py ~/.local/share/box/box-crash.log
  scripts/symbolize-crash.py crash.log --binary ./build/box

Box prints every frame as  #N 0xADDR /path/to/module+0xOFFSET. This maps
each offset back with addr2line -Cfipe, so local (unstripped) builds and
installed binaries both produce function/file/line names. Frames whose
module is missing from disk stay as offsets.
"""
import argparse
import os
import re
import subprocess
import sys

FRAME = re.compile(
    r"^#(?P<idx>\d+)\s+0x[0-9a-fA-F]+\s+"
    r"(?P<module>\S+)\+0x(?P<offset>[0-9a-fA-F]+)"
)


def resolve(module: str, offset: str, binary: str | None) -> str:
    path = module
    if binary and os.path.basename(module) == "box":
        path = binary
    if not os.path.isfile(path):
        return f"{module}+0x{offset}  (module not found)"
    try:
        out = subprocess.run(
            ["addr2line", "-C", "-f", "-i", "-p", "-e", path, f"0x{offset}"],
            check=False,
            capture_output=True,
            text=True,
            timeout=20,
        ).stdout.strip()
    except (OSError, subprocess.TimeoutExpired) as exc:
        return f"{module}+0x{offset}  ({exc})"
    return f"{module}+0x{offset}  ->  {out or '??'}"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("log", help="box-crash.log (the short report, not maps)")
    ap.add_argument("--binary", help="unstripped box binary for its frames")
    args = ap.parse_args()

    try:
        lines = open(args.log, encoding="utf-8", errors="replace").read().splitlines()
    except OSError as exc:
        print(f"cannot read {args.log}: {exc}", file=sys.stderr)
        return 2

    frames = 0
    for line in lines:
        m = FRAME.match(line.strip())
        if not m:
            continue
        frames += 1
        print(f"#{m.group('idx')}  " + resolve(m.group("module"), m.group("offset"),
                                               args.binary))
    if not frames:
        print("No module+offset frames found. Paste the first ~60 lines of the "
              "crash report (from '=== box crash' to the maps pointer).",
              file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
