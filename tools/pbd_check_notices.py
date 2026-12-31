#!/usr/bin/env python3
"""Checks that every upstream file the fork changed says so, with the dates.

    python tools/pbd_check_notices.py                   # each file has one notice
    python tools/pbd_check_notices.py --changed <rev>   # and it covers the commits since <rev>
    python tools/pbd_check_notices.py --write           # add missing notices, date the files you are changing today

The notice is "Modified by Project Backdash, <first day> to <last day>." or one day alone, in a comment at the top of the
file. SOURCE.md holds it for a file without comments.

Exit code: 0 when nothing is found, 1 on a finding, 2 when git cannot run.
"""
import argparse
import datetime
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pbd_check_format import BASE  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
DAY = r"\d{4}-\d{2}-\d{2}"
NOTICE = re.compile(rf"Modified by Project Backdash, ({DAY})(?: to ({DAY}))?\.")
TOP = 5  # the notice is within this many lines

SLASHES, HASH, XML = "// {}", "# {}", "<!-- {} -->"
COMMENT = {".cpp": SLASHES, ".h": SLASHES, ".hpp": SLASHES, ".glsl": SLASHES, ".rc": SLASHES, ".txt": HASH, ".readme": HASH,
           ".gitignore": HASH, ".md": XML, ".props": XML, ".vcxproj": XML, ".filters": XML,
           ".json": '  "vendor": {{"backdash.gg/notice": "{}"}},'}
BINARY = {".ico"}


def git(*args):
    return subprocess.run(["git", "-c", "core.quotePath=false", *args], cwd=ROOT, capture_output=True, check=True).stdout


def changed_files(*revs):
    """The upstream files that differ between `revs`, or between one and the working tree."""
    return git("diff", "--name-only", "--no-renames", "--diff-filter=M", *revs).decode().splitlines()


def kind(path):
    return Path(path).suffix or Path(path).name


def notice_text(first, last):
    return f"Modified by Project Backdash, {first}." if first == last else f"Modified by Project Backdash, {first} to {last}."


def dates(text):
    """The first and last day of the one notice at the top of `text`, or the reason there is none."""
    notices = list(NOTICE.finditer(text))
    if not notices or text.count("\n", 0, notices[0].start()) >= TOP:
        return None, "no dated change notice at the top"
    if len(notices) > 1:
        return None, "more than one change notice"
    first, last = notices[0].group(1), notices[0].group(2) or notices[0].group(1)
    try:
        ordered = datetime.date.fromisoformat(first) <= datetime.date.fromisoformat(last)
    except ValueError:
        ordered = False
    return ((first, last), None) if ordered else (None, "the change notice's dates are wrong")


def without_notice(text):
    return [line for line in text.splitlines() if not NOTICE.search(line)]


def with_notice(text, path, first, last):
    """`text` with its notice set to these days, or with a new one in the file's own comment style and line ending."""
    if NOTICE.search(text):
        return NOTICE.sub(notice_text(first, last), text, count=1)
    newline = "\r\n" if "\r\n" in text else "\n"
    mark = "\ufeff" if text.startswith("\ufeff") else ""
    lines = text.removeprefix(mark).split(newline)
    after = 2 if kind(path) == ".json" else 1 if lines[0].startswith(("<?xml", "#!")) else 0
    lines.insert(after, COMMENT[kind(path)].format(notice_text(first, last)))
    return mark + newline.join(lines)


def change_days(log):
    """The days in a `git log -p` whose commits changed more than the notice itself, newest first."""
    days, day = [], None
    for line in log.split("\n"):
        if re.fullmatch(rf"@{DAY}", line):
            day = line[1:]
        elif day and (line.startswith("Binary files ") or
                      line.startswith(("+", "-")) and not line.startswith(("+++ ", "--- ")) and not NOTICE.search(line)):
            days.append(day)
            day = None
    return days


def days_since(rev, path):
    return change_days(git("log", "--format=@%ad", "--date=short", "-p", "-U0", "--no-color", "--no-ext-diff",
                           f"{rev}..HEAD", "--", path).decode("utf-8", "replace"))


def read(path):
    if kind(path) in BINARY:
        # Only its own line, as the top of a text that has nothing else.
        lines = (ROOT / "SOURCE.md").read_text(encoding="utf-8").splitlines()
        return "\n".join(line for line in lines if f"`{path}`" in line and NOTICE.search(line))
    return (ROOT / path).read_bytes().decode("utf-8")


def check(rev):
    found = []
    touched = set(changed_files(rev, "HEAD")) if rev else ()
    for path in changed_files(BASE, "HEAD"):
        days, problem = dates(read(path))
        if not problem and path in touched:
            newest = max(days_since(rev, path), default="")
            if newest > days[1]:
                problem = f"changed on {newest}, but its notice ends on {days[1]}"
        if problem:
            found.append(f"{path}: {problem}")
    return found


def write():
    today = datetime.date.today().isoformat()
    editing = {path for path in changed_files("HEAD") if kind(path) not in BINARY and
               without_notice(read(path)) != without_notice(git("show", f"HEAD:{path}").decode("utf-8"))}
    for path in changed_files(BASE):
        if kind(path) in BINARY:
            continue  # SOURCE.md is edited by hand
        text = read(path)
        days, _ = dates(text)
        if days and path not in editing:
            continue
        history = [] if days else days_since(BASE, path)
        first = days[0] if days else min(history, default=today)
        last = today if path in editing else max(history, default=today)
        (ROOT / path).write_bytes(with_notice(text, path, first, last).encode("utf-8"))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--changed", metavar="REV")
    parser.add_argument("--write", action="store_true")
    options = parser.parse_args()
    try:
        if options.write:
            write()
        found = check(options.changed)
    except (OSError, subprocess.CalledProcessError) as error:
        print(getattr(error, "stderr", b"") or error, file=sys.stderr)
        return 2
    print(*found, f"changed upstream files without a correct notice: {len(found)}", sep="\n")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
