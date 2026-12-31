#!/usr/bin/env python3
"""Finds text that was encoded twice: UTF-8 read in a Windows code page and saved as UTF-8 again.

    python tools/pbd_check_text.py

A dash then reads as three odd characters, and no compiler or formatter minds. Every line the fork adds is checked, in
files of its own and in upstream's; upstream's own lines are not.

Exit code: 0 when nothing is found, 1 on a finding, 2 when git cannot run.
"""
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pbd_check_format import BASE  # noqa: E402

# One character of UTF-8 above ASCII, as bytes.
CHARACTER = re.compile(rb"[\xc2-\xdf][\x80-\xbf]|[\xe0-\xef][\x80-\xbf]{2}|[\xf0-\xf4][\x80-\xbf]{3}")
ABOVE_ASCII = re.compile(r"[^\x00-\x7f]{2,}")
HUNK = re.compile(r"^@@ -\S+ \+(\d+)(?:,(\d+))?")


def page_byte(character):
    """The byte Windows shows as `character`, or 0 when there is none. Windows shows the five bytes its code page does
    not assign as control characters."""
    try:
        return character.encode("cp1252")[0]
    except UnicodeEncodeError:
        return ord(character) if ord(character) < 0x100 else 0


def encoded_twice(line):
    """The text before the second encoding of each place in `line` that was encoded twice."""
    found = []
    for run in ABOVE_ASCII.finditer(line):
        read = bytes(map(page_byte, run.group()))
        for match in CHARACTER.finditer(read):
            try:
                found.append(match.group().decode("utf-8"))
            except UnicodeDecodeError:  # an overlong form or a surrogate
                continue
    return found


def findings(diff):
    """(path, line, the text meant) for every place encoded twice in the added lines of a diff without context."""
    path, number, left, found = "", 0, 0, []
    for line in diff.split("\n"):
        hunk = HUNK.match(line)
        if hunk:
            number = int(hunk.group(1))
            left = int(hunk.group(2) or 1)
        elif not left and line.startswith("+++ "):
            path = line[4:].removeprefix("b/").rstrip("\t")
        elif left and line.startswith("+"):
            found += [(path, number, meant) for meant in encoded_twice(line[1:])]
            number += 1
            left -= 1
    return found


def main():
    try:
        out = subprocess.run(["git", "-c", "core.quotePath=false", "diff", "--unified=0", "--no-color", "--no-ext-diff",
                              "--ignore-submodules", BASE, "HEAD", "--", ":/"], capture_output=True)
    except OSError as error:
        print(error, file=sys.stderr)
        return 2
    if out.returncode:
        print(out.stderr.decode("utf-8", "replace").strip(), file=sys.stderr)
        return 2
    found = findings(out.stdout.decode("utf-8", "replace"))
    for path, line, meant in found:
        print(f"{path}:{line}: encoded twice, meant {ascii(meant)}")
    print(f"lines added on top of upstream: {len(found)} findings")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
