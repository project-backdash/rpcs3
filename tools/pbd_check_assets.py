#!/usr/bin/env python3
"""Check docs/pbd-assets.json against a checkout containing the upstream base (no build or network)."""

import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path

from pbd_check_format import BASE

ROOT = Path(__file__).resolve().parents[1]
LIST = "docs/pbd-assets.json"
FONTS = "rpcs3/Emu/RSX/Overlays/PbdFonts/"
ATLAS = "rpcs3/Emu/RSX/Overlays/pbd/pbd_glyph_atlas"
MAPPINGS = "rpcs3/Input/pbd_gamecontrollerdb."
SLOTS = "rpcs3/Emu/PBD/core/game/pbd_hle_pinned_order.inc"
STAGES = "rpcs3/Emu/PBD/core/match/pbd_stage_names.h"
GENERATOR = "tools/pbd_practice_glyphs.py"
MEDIA = set(".ico .icns .cur .png .svg .jpg .jpeg .bmp .gif .webp .avif .dds .ttf .otf .woff .woff2 .flac .wav .ogg .mp3 .mp4 .webm".split())
MEDIA.update(".ttc .eot .tga .tiff .tif .apng .jxl .opus .m4a .aac .mid .midi .mkv .mov".split())
TEXT = {".h", ".cpp", ".inc", ".txt", ".license", ".svg", ".json", ".pbd", ".py"}
SOURCE = {".py", ".cpp", ".h", ".hpp", ".cc", ".ps1", ".sh", ".cmake", ".props", ".vcxproj", ".filters", ".md"}


def unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate key: {key}")
        result[key] = value
    return result


def listed(document):
    files = {}
    if not isinstance(document, dict) or not isinstance(document.get("groups"), list) or not document["groups"]:
        raise ValueError("expected nonempty asset groups")
    for group in document["groups"]:
        if not isinstance(group, dict) or any(not isinstance(group.get(k), str) or not group[k].strip()
                for k in ("asset", "origin", "owner", "licence", "made")):
            raise ValueError("missing asset, origin, owner, licence or production details")
        if not isinstance(group.get("files"), dict) or not group["files"]:
            raise ValueError(f"no files: {group['asset']}")
        for name, digest in group["files"].items():
            if name in files:
                raise ValueError(f"listed twice: {name}")
            kind = classify(name)
            if not kind or group.get("kind") != kind:
                raise ValueError(f"wrong or missing asset kind: {name} (expected {kind})")
            if not isinstance(digest, str) or not re.fullmatch("[0-9a-f]{64}", digest):
                raise ValueError(f"invalid SHA-256: {name}")
            files[name] = digest
    return files


def classify(name):
    """Identify separate data inputs, including non-media fixtures and the atlas generator."""
    if name.startswith((FONTS, ATLAS, MAPPINGS)) or name in {SLOTS, STAGES}:
        return "runtime"
    path = Path(name)
    if path.name in {".gitattributes", ".gitignore"}:
        return None
    suffix = path.suffix.lower()
    if "testdata" in path.parts or "fixtures" in path.parts:
        return "fixture"
    if name.startswith(("rpcs3/tests/", "core/fuzz/")) and suffix not in SOURCE:
        return "fixture"
    if name == GENERATOR or (name.startswith("tools/") and suffix not in SOURCE):
        return "tool"
    return "runtime" if suffix in MEDIA else None


def candidates(root, base=BASE):
    def paths(*args):
        output = subprocess.check_output(["git", *args, "--"], cwd=root)
        return (os.fsdecode(p) for p in output.split(b"\0") if p)

    # Include staged, unstaged and not-yet-staged additions. Exclude upstream's unchanged assets.
    names = set(paths("diff", "--no-renames", "--diff-filter=AMT", "--name-only", "-z", base))
    names.update(paths("ls-files", "--others", "--exclude-standard", "-z"))
    # The build copies this entire directory, including files ignored by Git.
    names.update(p.relative_to(root).as_posix() for p in (root / FONTS).rglob("*") if not p.is_dir())
    return {name for name in names if classify(name)}


def findings(root, names, files):
    errors = [f"unlisted: {n}" for n in sorted(names - files.keys())]
    errors += [f"listed but absent or not a fork asset: {n}" for n in sorted(files.keys() - names)]
    for name in sorted(names & files.keys()):
        path = root / name
        if path.resolve() != path or not path.is_file():
            errors.append(f"not a regular asset file: {name}")
            continue
        data = path.read_bytes()
        if path.suffix.lower() in TEXT:
            data = data.replace(b"\r\n", b"\n")
        digest = hashlib.sha256(data).hexdigest()
        if digest != files[name]:
            errors.append(f"SHA-256 mismatch: {name} (got {digest})")
    return errors


def main():
    try:
        files = listed(json.loads((ROOT / LIST).read_text(encoding="utf-8"), object_pairs_hook=unique))
        errors = findings(ROOT, candidates(ROOT), files)
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"Cannot check {LIST}: {exc}", file=sys.stderr)
        return 1
    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    print(f"{LIST}: {len(files)} source files match")
    return 0


if __name__ == "__main__":
    sys.exit(main())
