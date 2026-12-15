#!/usr/bin/env python3
"""Writes SOURCE.md: what this fork changes against upstream RPCS3, read from git, plus the build notes.

Run from anywhere inside the repository:

    python tools/pbd_source_md.py [--rev HEAD | --staged] [--out SOURCE.md]

Use --staged to commit SOURCE.md with the changes it describes. For a release copy, use --build TAG
and --exe-sha256 HASH with --out outside the checkout. Committing the digest after the build would
change the tree embedded in the player.
"""
import argparse
import fnmatch
import subprocess
from pathlib import Path

BASE = "47599599a4cea37f350eb0936d7c5e4de6f7bf57"

# Groups for the files the fork adds. The first group whose pattern matches a path takes it. Most groups are one area
# of rpcs3/Emu/PBD (core rules and guest-layout policies, emulator adapters, and platform services; see
# ARCHITECTURE.md), together with the files that serve the area beside the upstream code they extend.
AREA = "rpcs3/Emu/PBD/*/"
MODULES = [
    ("Platform services",
     "Native environment, storage, transport, input, window, encoding and audio implementations behind the shared contracts.",
     ["rpcs3/Emu/PBD/platform/*"]),
    ("Standalone core",
     "The independent header target, example host and selected behavior fixtures.",
     ["core/*"]),
    ("Rollback",
     "The game's frame boundary, input delay, checkpoints of guest state, restore and re-execution of ticks (the "
     "rollback itself), the tags that tie each presented frame to the tick that built it, and the session object that "
     "drives a tick.",
     [AREA + "rollback/*"]),
    ("Peer link",
     "The peer protocol over UDP: message layout, authentication, endpoints, timing and the recovery of a lost path.",
     [AREA + "peer/*"]),
    ("Replays",
     "Recording games as input and replaying them with pause, frame step, speed and takeover.",
     [AREA + "replay/*"]),
    ("Practice",
     "Practice mode: the dummy's recordings and movement, wall positions, the Practice menus and their controls.",
     [AREA + "practice/*"]),
    ("Matches",
     "What surrounds a match between two players: the channel to the launcher for a set of games, the select "
     "countdowns, VS cards, rematches and rules, the direct start of a match, offline Versus, and watching a lobby game "
     "from its confirmed inputs with the watcher's own screen and chat.",
     [AREA + "match/*"]),
    ("Custom looks",
     "Custom costume records, their catalogue and wire shape, the costume select, and the editor with its photo.",
     [AREA + "customs/*"]),
    ("Input",
     "Scripted and live controller input, controller settings and takeover, the pad handlers of a session, and the "
     "session input the emulator's pad module supplies when the game reads its pads.",
     [AREA + "input/*", "rpcs3/Input/pbd_*", "rpcs3/Emu/Cell/Modules/pbd_*"]),
    ("Display, overlays and the game window",
     "Frame presentation and its pacing, in-game settings, the in-game menus and overlays with their fonts and glyphs, "
     "clips, and the game window hosted inside the launcher's window: the emulator draws into a child window, reads the "
     "keyboard as raw input, takes the launcher's window requests over a local pipe and records how frames and keys "
     "travelled for the run summary (see `docs/design/game-hosting.md`).",
     [AREA + "display/*", "rpcs3/Emu/RSX/*", "rpcs3/rpcs3qt/*", "rpcs3/util/pbd_clip*", "rpcs3/util/pbd_frame_copy.h"]),
    ("Supported profile",
     "Supported-profile identifiers: addresses and digests compared with the loaded game before a feature turns on. "
     "The folder also holds the dispatch of the emulator's callbacks at those addresses and the pinned HLE order.",
     [AREA + "game/*"]),
    ("Session",
     "One run of the game from boot to exit: the boot request, mode and options, the agreement between the two PCs at "
     "each game start, records, health, timing samples and sound.",
     [AREA + "session/*", "rpcs3/Emu/Audio/*"]),
    ("Helpers",
     "JSON, the `PBD_*` environment switches, and what the program learns about the system it runs on.",
     [AREA + "util/*", "rpcs3/util/pbd_*", "rpcs3/Crypto/*"]),
    ("Unit tests",
     "GoogleTest tests of the pieces that need no running emulator, built into upstream's `rpcs3_test` program with the "
     "rest of the solution (`pbd_tests.props` and `pbd_tests.cmake` list them). `rpcs3_test --gtest_filter=Pbd*` runs "
     "them with the normal GoogleTest results.",
     ["rpcs3/tests/pbd/*"]),
    ("Documentation, build scripts and generators",
     "The fork's own pages, design notes, the build scripts and dependency lock, the source checks, "
     "this file's generator and the generators of checked-in tables.",
     ["docs/*", "tools/*", "Utilities/*.mjs", "README*", "ARCHITECTURE.md", "KNOWN-DEBT.md", "CHECKS.md",
      ".clang-format-ignore", ".gitattributes", ".github/*"]),
]

STATIC_TAIL = """\
## Building

In a Git checkout, follow [BUILDING.md](BUILDING.md) for Windows or Linux. If you have a patch kit instead,
follow its preparation instructions to reconstruct the checkout first.

Both builds embed the [native build family](docs/pbd-build-family.md). Compare the source tree in the
release record with the output of `git rev-parse "HEAD^{tree}"` in a clean checkout. Rebuilding the same
tree with different tools can change the executable's SHA-256.

## Naming

Source files, namespaces and new settings use `pbd` / `PBD`; `rpcs3/Emu/PBD/core/util/pbd_env.h` reads
`PBD_*` environment names. Stored input headers, peer aliases, diagnostic magics, replay carry schemas,
first-run records, compiled-object prefixes and JIT link symbols retain their exact compatibility bytes.
[Compatibility identifiers](docs/compatibility-identifiers.md) lists each family, its owner, readers and current
producer. These spellings are retained; no removal version is specified. [Environment controls](docs/environment-controls.md)
distinguishes player settings, observation and diagnostic execution. [Architecture](ARCHITECTURE.md#layout)
qualifies the include, guest-layout and emulator boundaries within core.

## Licence

RPCS3 is free software under the GNU General Public License, version 2 (`LICENSE`, unchanged from upstream). The
PROJECT BACKDASH changes use GPL-2.0-only. Copyright © 2026 DeeSam. Contact deesam@backdash.gg.
The SDL controller database keeps its zlib notice in `rpcs3/Input/pbd_gamecontrollerdb.LICENSE`. The fonts in
`rpcs3/Emu/RSX/Overlays/PbdFonts` are under the SIL Open Font License 1.1 (`OFL-Barlow.txt`, `OFL-PBD.txt`).

## What this repository does not contain

No game, game update, firmware, licence file, save data, savestate, memory dump or checkpoint. To play you need your
own legally obtained copy of the game and your own PS3 firmware. The code does refer to the game: it checks the title
ID before enabling netplay features, and it holds guest memory addresses and SHA-256 digests, which the emulator compares
with the loaded game before a feature turns on. At those addresses the code also invokes some of the title's routines
and places probes whose answer decides whether a routine runs: draw routines do not run again on re-executed frames,
nor the pause-menu draws while the Practice menu is open or the profile draws while the Customize editor is open. The
session rules decide which fighters are selectable and whether Rematch is held; at those checks a probe returns the
session's answer in place of the routine's. The fork writes the session stage list and changes local customization
state at startup. See ARCHITECTURE.md (Peer contract) for the affected records and timing.

## Compatibility identifiers

`rpcs3/Emu/PBD/core/game/pbd_supported_game.h` and the callback sites hold guest addresses, the executable identity and
SHA-256 digests of the code spans each feature depends on. The emulator compares them with the player's loaded game
before a feature or state operation that depends on them turns on; on any difference that feature stays off.

During the existing VS Setup boot, the emulator reads one costume resource from the player's archive using the
running executable's format parameters. It checks all 86 positions before writing item sets and colour counts.
`rpcs3/Emu/PBD/core/customs/pbd_custom_catalogue_format.h` defines the file format and pins the SHA-256 digests of
the file and executable row pairs. Without a verified catalogue, Setup and stock play remain available.

The game's fighter and stage names appear where the fork shows or files them.
`rpcs3/Emu/PBD/emulator/customs/pbd_costume_panel.h` and `rpcs3/Emu/PBD/core/customs/pbd_custom_files.h` hold the 35
fighters' display names and file-name ids (the costume panel's label, custom-look picture files and the ids a
Customize request is checked against). `rpcs3/Emu/PBD/core/match/pbd_stage_names.h`, generated by
`Utilities/pbd_stage_names_gen.mjs` from the launcher's stage-name list, holds the 34 stage names the VS cards and
Practice show. The Practice menu's wavedash hint (`rpcs3/Emu/PBD/core/practice/pbd_practice_menu.h`) names the
three fighters who can wavedash.

The pinned HLE-slot order is emulator compatibility data, described in [docs/pbd-hle-order.md](docs/pbd-hle-order.md).

## Contact

https://backdash.gg, deesam@backdash.gg
"""


def git(root, *args):
    return subprocess.run(["git", "-C", str(root), *args], check=True, capture_output=True, text=True,
                          encoding="utf-8").stdout


def module_of(path):
    for index, (_, _, patterns) in enumerate(MODULES):
        if any(fnmatch.fnmatchcase(path, pattern) for pattern in patterns):
            return index
    return None


def changes(root, rev):
    """(status, path, added, removed) for every path that differs from the base, SOURCE.md left out."""
    stats = {}
    target = ["--cached", BASE] if rev is None else [BASE, rev]
    for line in git(root, "diff", "--numstat", "-M", *target).splitlines():
        added, removed, path = line.split("\t", 2)
        if " => " in path:
            path = path.split(" => ")[-1].replace("}", "").strip()
        stats[path] = (added, removed)
    rows = []
    for line in git(root, "diff", "--name-status", "-M", *target).splitlines():
        fields = line.split("\t")
        status, path = fields[0][0], fields[-1]
        if path == "SOURCE.md":
            continue
        added, removed = stats.get(path, ("-", "-"))
        rows.append((status, path, added, removed))
    return rows


def count(value):
    return "binary" if value == "-" else value


def render(root, rev, build, exe_sha256):
    base_line = git(root, "log", "-1", "--date=short", "--format=%ad, \"%s\"", BASE).strip()
    rows = changes(root, rev)
    added_lines = sum(int(a) for _, _, a, _ in rows if a != "-")
    removed_lines = sum(int(r) for _, _, _, r in rows if r != "-")
    by_status = {s: sum(1 for row in rows if row[0] == s) for s in "AMDR"}
    out = [
        "# PROJECT BACKDASH emulator: source",
        "",
        "Generated by `tools/pbd_source_md.py` from `git diff` against the upstream base; do not edit by hand.",
        "",
        "This is RPCS3, the open-source PlayStation 3 emulator, with rollback netplay, replays, spectating and Practice",
        "added for one supported game profile (NPUB30009). This repository is the",
        "emulator half of PROJECT BACKDASH (PBD, https://backdash.gg). It is a modified copy of RPCS3, not an official RPCS3",
        "project, and the RPCS3 team does not support it. Please report problems with it to PROJECT BACKDASH, not to RPCS3.",
        "",
        "## Base and size",
        "",
        f"- Upstream: RPCS3 commit [`{BASE}`](https://github.com/RPCS3/rpcs3/commit/{BASE}) ({base_line}), unchanged,",
        "  as the base of the fork.",
        f"- Changes on top of it: {len(rows)} files ({by_status['A']} added, {by_status['M']} changed, "
        f"{by_status['D']} deleted, {by_status['R']} renamed), {added_lines} lines added and {removed_lines} removed,",
        "  excluding this generated inventory.",
    ]
    if build:
        out.append(f"- Release build: {build}" + (f", `rpcs3.exe` SHA-256 `{exe_sha256}`." if exe_sha256 else "."))
    out += [
        "",
        "## Comparing the fork with upstream",
        "",
        "To inspect the complete change at the checked-out revision, run this from the repository root.",
        "",
        "```",
        f"git diff --binary {BASE} HEAD -- .",
        "```",
        "",
        "This comparison includes the inventory and tests. For a binary distribution, use its versioned source",
        "record and verify the base, patch digest and reconstructed tree before comparing builds.",
        "",
        "## What the fork adds",
        "",
    ]
    grouped = {}
    other = []
    for row in rows:
        if row[0] in "MD":
            continue
        index = module_of(row[1])
        (grouped.setdefault(index, []) if index is not None else other).append(row)
    for index, (title, description, _) in enumerate(MODULES):
        members = grouped.get(index)
        if not members:
            continue
        out += [f"### {title}", "", description, "", "| File | Lines |", "|---|---|"]
        out += [f"| `{path}` | {count(added)} |" for _, path, added, _ in sorted(members, key=lambda row: row[1])]
        out.append("")
    if other:
        out += ["### Other added files", "", "| File | Lines |", "|---|---|"]
        out += [f"| `{path}` | {count(added)} |" for _, path, added, _ in sorted(other, key=lambda row: row[1])]
        out.append("")
    modified = sorted((row for row in rows if row[0] == "M"), key=lambda row: row[1])
    out += [
        "## Upstream files the fork changes",
        "",
        "In source files these are the integration points: the places where upstream code reaches the files above, or",
        "where upstream behaviour changes for a session. `README.md` and `.github/CONTRIBUTING.md` are the fork's own",
        "pages; upstream's README is kept as `README.rpcs3.md`. Every other upstream file is exactly upstream's.",
        "",
        f"`git log {BASE[:8]}..HEAD -- <file>` lists PROJECT BACKDASH's changes to each file.",
        "",
        "| File | Added | Removed |",
        "|---|---|---|",
    ]
    out += [f"| `{path}` | {count(added)} | {count(removed)} |" for _, path, added, removed in modified]
    deleted = sorted(row[1] for row in rows if row[0] == "D")
    if deleted:
        out += [
            "",
            "## Upstream files the fork removes",
            "",
            "These point people to RPCS3's own support, funding and issue tracker, which do not cover this fork.",
            "",
        ]
        out += [f"- `{path}`" for path in deleted]
    out += ["", STATIC_TAIL]
    return "\n".join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--rev", default="HEAD", help="the commit to describe (default HEAD)")
    parser.add_argument("--staged", action="store_true", help="describe the staged tree instead of a commit")
    parser.add_argument("--build", help="release build tag, for example pbd-1.0.0")
    parser.add_argument("--exe-sha256", help="SHA-256 of the released rpcs3.exe")
    parser.add_argument("--out", help="output path (default SOURCE.md at the repository root)")
    args = parser.parse_args()
    root = Path(git(Path(__file__).resolve().parent, "rev-parse", "--show-toplevel").strip())
    text = render(root, None if args.staged else args.rev, args.build, args.exe_sha256)
    out = Path(args.out) if args.out else root / "SOURCE.md"
    out.write_text(text, encoding="utf-8", newline="\n")
    print(f"wrote {out}")


if __name__ == "__main__":
    main()
