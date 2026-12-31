#!/usr/bin/env python3
"""Checks allowed includes and concrete emulator names in rpcs3/Emu/PBD/core.

    python tools/pbd_check_core.py              includes and names, read from the sources
    python tools/pbd_check_core.py --compile    also compiles every core header on its own

A file under core may include the C++ standard library, portable library headers, other core files, the
RPCS3 headers named in ALLOWED, and third-party sources by a path into 3rdparty/. Code that needs more of RPCS3 (guest
memory, a PPU thread, RSX, the system object, its utilities) belongs under rpcs3/Emu/PBD/emulator; ARCHITECTURE.md
describes core, emulator and platform.

An include list is not the whole story. A file can use the emulator through whatever includes it: a "steps" header
that defines a member of the session object, a header that logs through a channel declared elsewhere. So the check
also looks for the emulator's names in core's code. --compile parses each core header as the only include of a
source file. It does not establish template instantiation, link closure or independence from the guest layout.
It needs MSVC's cl on PATH (a Visual Studio developer prompt).

Every name a session can end with is also listed in docs/design/session-ends.md, which this compares with the sources:
a name written at an ending has a row, a listed name is still in the code, and no ending at a guard goes unnamed.

Exit code: 0 when core is clean, 1 on a finding, 2 when git or the compiler cannot run.
"""
import argparse
import os
import posixpath
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

CORE = "rpcs3/Emu/PBD/core/"
# RPCS3 headers without emulator state that core may use: the fixed-width integer names, and the SHA-256 that RPCS3
# bundles with its helpers.
ALLOWED = {"rpcs3/util/types.hpp", "rpcs3/Crypto/sha256.h", "rpcs3/Crypto/utils.h"}
CPP = re.compile(r"\.(h|hpp|cpp|inc)$")
INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*(?:"([^"\n]+)"|<([^>\n]+)>)', re.M)
# Where the compilers look after the including file's own folder.
ROOTS = ("rpcs3", "")

FS_NAME = re.compile(r"(?<![\w:])fs::")
# What only the emulator declares. A core file that uses one of these compiles only inside an emulator source file.
EMULATOR_NAMES = (
    (re.compile(r"\bEmu\."), "the system object (Emu.)"),
    (re.compile(r"\bvm::"), "guest memory (vm::)"),
    (re.compile(r"\bg_(?:cfg|fxo)\b"), "the emulator's configuration or state (g_cfg, g_fxo)"),
    # A file may name a namespace of its own pad; these two names are the emulator's.
    (re.compile(r"(?<![\w:])pad::(?:g_pad_mutex|get_pad_thread)\b"), "the pad thread (pad::)"),
    (re.compile(r"\brsx::"), "the renderer (rsx::)"),
    (re.compile(r"\b(?:ppu|cpu|spu)_thread\b"), "an emulator thread"),
    (FS_NAME, "RPCS3's file utilities (fs::)"),
    (re.compile(r"\b\w+_log\.(?:error|warning|notice|success|fatal|trace|todo)\("), "an RPCS3 log channel"),
    (re.compile(r"\brollback_session::"), "a member of the rollback session object"),
)
# A file may name the standard library's filesystem `fs` for itself.
OWN_FS = re.compile(r"\bnamespace\s+fs\s*=\s*std::filesystem\b")
# Read comments and literals together so // or /* in a string cannot hide the code after it.
# A quote straight after a digit separates digits (1'000).
NOT_CODE = re.compile(
    r"""//(?:\\\n|[^\n])*|/\*.*?\*/|R"([^()\s\\]{0,16})\(.*?\)\1"|"(?:\\.|[^"\\\n])*"|(?<![0-9A-Fa-f])'(?:\\.|[^'\\\n])*'""",
    re.S)

ENDS = "docs/design/session-ends.md"
EMULATOR = "rpcs3/Emu/PBD/"
# Where an ending's name is written as a literal: the calls that end a session or refuse its setup, and a fault that a
# later ending takes. Throw break's refuse() ends at a guard; other refuse() calls do not.
END_NAMES = tuple(re.compile(pattern) for pattern in (
    r'\b(?:end_at_guard|fail|terminal|refuse_replay_boot|refuse_history|end)\(\s*(?:[\w.]+,\s*[\w.]+,\s*)?"(\w+)"',
    r'\bfault\s*=\s*"(\w+)"'))
# Argument positions after the first comma. A timeout can have a callback after the reason.
REASON_ARGUMENTS = {"require": (-1,), "optional_number": (-1,), "named_boundary": (-1,),
                    "required_u32": (-2, -1), "expired": (0,), "wait_timeout": (2,)}
REASON_CALL = re.compile(rf'\b({"|".join(REASON_ARGUMENTS)})\s*\(')
ARGUMENT = re.compile(r'[(),]')
MATCH_SETTINGS = CORE + "match/pbd_match_settings.cpp"
# Setup parsers carry their refusal's name in the thrown error.
ERROR_NAME = re.compile(r'\bupdate_script_error\{\s*"([^"]*)"')
# The legacy replay reader returns its error to require() in pbd_replay_script.cpp.
REPLAY_READER = CORE + "input/pbd_input_script_format.cpp"
REPLAY_ERROR = re.compile(r'\b\w+\.error\s*=\s*"([^"]*)"')
# Functions that return an ending's name for a caller to pass on.
NAME_SOURCE = re.compile(r"\bwait_reason\([^;{)]*\)\s*\{.*?\n\t\}", re.S)
RETURNED_NAME = re.compile(r'\breturn "([^"]*)"')
THROW_BREAK_NAME = re.compile(r'\brefuse\("([a-z0-9_]+)"')
# A guard's end that names nothing, or names it by hand instead of through end_at_guard().
UNNAMED_END = re.compile(r"\bfinish\([^;]*\bguard_failed\s*\);|\bguard_(?:failure|detail)\.store\(")
END_OWNER = "rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session.cpp"

# The definitions of buildfiles/msvc/rpcs3_default.props that change what a header sees.
DEFINES = ("NOMINMAX", "_ENABLE_EXTENDED_ALIGNED_STORAGE", "_SILENCE_CXX17_ITERATOR_BASE_CLASS_DEPRECATION_WARNING",
           "_HAS_EXCEPTIONS=0")
COMPILER_ERROR = re.compile(r": (?:fatal )?error ")

# Production OS services belong in these implementation directories. Tests may exercise a native implementation directly.
ADAPTERS = ("rpcs3/Emu/PBD/platform/",)
# Windows headers without their ".h", and the starts of the names of the Direct3D, Media Foundation and WRL headers.
WINDOWS_HEADERS = set("""
    audiopolicy avrt bcrypt codecapi combaseapi comdef dbghelp dwmapi fileapi handleapi hidusage io mmdeviceapi mmsystem
    namedpipeapi objbase objidl oleidl processthreadsapi propvarutil psapi sddl securitybaseapi setupapi shellapi
    shellscalingapi shlobj strmif synchapi tlhelp32 winbase wincon windef windows windowsx winerror wingdi winioctl winnt
    winreg winsock2 winternl winuser ws2tcpip
    """.split())
WINDOWS_HEADER_STARTS = ("d3d", "dxgi", "mf", "wrl/")
# Windows functions, each also with the endings Ex, A and W. A function whose name begins like one of the starts counts
# without being listed.
WINDOWS_CALLS = """
    AddVectoredExceptionHandler AllowSetForegroundWindow BitBlt CancelSynchronousIo ClientToScreen CloseHandle
    CommandLineToArgv ConnectNamedPipe DeleteFile DisconnectNamedPipe DuplicateHandle EnumDisplayDevices
    EnumDisplayMonitors EqualRect FlushFileBuffers GdiFlush IntersectRect IsIconic IsWindowVisible
    K32GetProcessMemoryInfo LocalFree MapVirtualKey MonitorFromPoint MonitorFromRect MonitorFromWindow MoveFile MulDiv
    OffsetRect OpenProcess OutputDebugString ProcessIdToSessionId QueryPerformanceCounter QueryPerformanceFrequency
    QueryThreadCycleTime ReadFile RegCloseKey RegCreateKey RegDeleteKey RegEnumKey RegLoadKey RegOpenKey RegQueryValue
    RegRestoreKey RegSaveKey RegSetValue ReleaseCapture ReleaseDC RemoveVectoredExceptionHandler ResetEvent
    ScreenToClient SelectObject TerminateProcess TerminateThread Thread32First Thread32Next UnhookWinEvent VkKeyScan
    WindowFromPoint WriteFile _commit _fileno _wfopen _wgetenv _wputenv_s closesocket gmtime_s ioctlsocket
    """.split()
WINDOWS_CALL_STARTS = "Co Create D3D Dwm Get MF Register SH Set Unregister Virtual WSA WaitFor".split()
WINDOWS_CALL = re.compile(rf"(?<![.>\w])(?:(?:{'|'.join(WINDOWS_CALLS)})(?:Ex)?[AW]?|(?:{'|'.join(WINDOWS_CALL_STARTS)})[A-Z\d]\w*)\s*\(")
# Functions of the emulator that such a start would catch.
EMULATOR_METHODS = {"GetEmulationIdentifier", "GetGpr", "GetHandler", "GetHookHits", "GetInfo", "GetPads", "GetTitleID",
                    "GetVr", "SetContinuousMode", "SetGpr", "SetVr", "SetWriteCallback"}


def windows_header(written):
    name = written.lower()
    return name.startswith(WINDOWS_HEADER_STARTS) or name.removesuffix(".h") in WINDOWS_HEADERS


def platform_findings(path, text):
    """Reject native Windows services outside implementation adapters, even inside an OS guard."""
    if path.startswith(ADAPTERS) or "/tests/" in path:
        return []
    found = []
    for match in INCLUDE.finditer(code_only(text, keep_strings=True)):
        written = match.group(1) or match.group(2)
        if windows_header(written):
            found.append((text.count("\n", 0, match.start()) + 1, "Windows-only header " + written))
    code = code_only(text)
    for match in WINDOWS_CALL.finditer(code):
        name = match.group(0).rstrip(" (")
        if name not in EMULATOR_METHODS:
            found.append((code.count("\n", 0, match.start()) + 1, "Windows-only call " + name))
    return sorted(found)


def resolve(tracked, folder, written, quoted):
    """The tracked file an include names, or the path it reaches when git does not track it (a system or library
    header, or a file inside a submodule)."""
    bases = ((folder,) if quoted else ()) + ROOTS
    for base in bases:
        candidate = posixpath.normpath(posixpath.join(base, written))
        if candidate in tracked:
            return candidate
    return posixpath.normpath(posixpath.join(folder, written)) if quoted and written.startswith(".") else written


def findings(tracked, path, text):
    """(line, include as written) for every include of `path` that leaves core."""
    found = []
    for match in INCLUDE.finditer(code_only(text, keep_strings=True)):
        written = match.group(1) or match.group(2)
        target = resolve(tracked, posixpath.dirname(path), written, quoted=match.group(1) is not None)
        if target.startswith(CORE) or target in ALLOWED or target.startswith("3rdparty/") or target not in tracked:
            continue
        found.append((text.count("\n", 0, match.start()) + 1, written))
    return found


def code_only(text, keep_strings=False):
    """Blank comments and literals in place. Includes and reason codes need ordinary quoted strings."""
    def replace(match):
        token = match.group()
        if keep_strings and token.startswith('"'):
            return token
        return re.sub(r"[^\n]", " ", token)

    return NOT_CODE.sub(replace, text)


def uses(text):
    """(line, what it is) for each of the emulator's names that the code of `text` uses, at its first use."""
    code = code_only(text)
    own_fs = OWN_FS.search(code) is not None
    found = []
    for pattern, what in EMULATOR_NAMES:
        match = None if own_fs and pattern is FS_NAME else pattern.search(code)
        if match:
            found.append((code.count("\n", 0, match.start()) + 1, what))
    return sorted(found)


def call_names(code, masked):
    """Read the reason arguments even when a condition contains a lambda or a quoted setting name."""
    for call in REASON_CALL.finditer(masked):
        depth = 1
        commas = []
        for token in ARGUMENT.finditer(masked, call.end()):
            if token.group() == "(":
                depth += 1
            elif token.group() == ")":
                depth -= 1
                if not depth:
                    break
            elif depth == 1:
                commas.append(token.start())
        if depth or not commas:
            continue
        arguments = list(zip(commas, commas[1:] + [token.start()]))
        seen = set()
        for index in REASON_ARGUMENTS[call[1]]:
            if not -len(arguments) <= index < len(arguments):
                continue
            start, end = arguments[index]
            # Also cover a parser's fallback, e.g. error ? error : "session_replay_invalid".
            name = re.search(r'(?:^|:)\s*"([^"]*)"\s*$', code[start + 1:end])
            if name and name[1] not in seen:
                seen.add(name[1])
                yield name[1], call.start()


def end_findings(sources, table):
    """(path, line, what) for the differences between the endings in `sources` (path -> text) and the table."""
    listed = {}
    for number, row in enumerate(table.splitlines(), 1):
        if row.startswith("| `"):
            for name in re.findall(r"`(\w+)`", row.split("|")[1]):
                listed.setdefault(name, number)
    found = []
    written = set()
    for path, text in sources.items():
        code = code_only(text, keep_strings=True)
        masked = code_only(text)
        written.update(re.findall(r'"(\w+)"', code))
        if path.startswith(EMULATOR + "core/"):
            # Core ends nothing itself; only its setup refusals and faults name an end.
            patterns = END_NAMES[1:]
            if path == REPLAY_READER:
                patterns += (REPLAY_ERROR,)
            if path == MATCH_SETTINGS:
                patterns += (RETURNED_NAME,)
        else:
            patterns = END_NAMES + ((THROW_BREAK_NAME,) if path.endswith("pbd_throw_break_steps.cpp") else ())
        names = [(match.group(1), match.start()) for pattern in patterns + (ERROR_NAME,)
                 for match in pattern.finditer(code) if not masked[match.start()].isspace()]
        names.extend(call_names(code, masked))
        names += [(match.group(1), source.start() + match.start())
                  for source in NAME_SOURCE.finditer(code) for match in RETURNED_NAME.finditer(source.group(0))]
        for name, start in names:
            line = code.count("\n", 0, start) + 1
            if name not in listed:
                found.append((path, line, f"ends as {name}, which {ENDS} does not list"))
            if not re.fullmatch(r"[a-z][a-z0-9_]*", name):
                found.append((path, line, f"ends as {name}, which is not a lowercase reason code"))
        if path != END_OWNER:
            for match in UNNAMED_END.finditer(masked):
                found.append((path, code.count("\n", 0, match.start()) + 1, "ends at a guard without end_at_guard()"))
    found += [(ENDS, number, f"lists {name}, which the code no longer has") for name, number in listed.items() if name not in written]
    return sorted(found)


def unit(header):
    """The source file that includes `header` and nothing else, the way the emulator's own sources name it."""
    return f'#include "{posixpath.relpath(header, "rpcs3")}"\n'


def compile_alone(root, headers, jobs, compiler_name="cl", strict=False):
    """(header, the compiler's first errors) for every header that does not compile as a source file's only include.
    Nothing is written into the tree: cl parses and stops (/Zs)."""
    compiler = shutil.which(compiler_name)
    if compiler is None:
        raise OSError(f"{compiler_name} is not on PATH: use an initialized compiler environment")
    command = [compiler, "/nologo", "/Zs", "/std:c++latest", "/utf-8", "/EHsc", "/W0", "/constexpr:steps16777216",
               *(f"/D{name}" for name in DEFINES), f"/I{root / 'rpcs3'}", f"/I{root}"]

    if strict:
        command = [arg for arg in command if arg != "/W0"] + ["/W4", "/WX", "/permissive-"]

    with tempfile.TemporaryDirectory() as folder:
        def attempt(numbered):
            index, header = numbered
            source = Path(folder) / f"{index}.cpp"
            source.write_text(unit(header), encoding="utf-8")
            done = subprocess.run([*command, str(source)], cwd=folder, capture_output=True, text=True,
                                  encoding="utf-8", errors="replace", check=False)
            if done.returncode == 0:
                return None
            errors = [line.strip().replace(f"{root}{os.sep}", "") for line in done.stdout.splitlines()
                      if COMPILER_ERROR.search(line)]
            return header, errors[:3]

        with ThreadPoolExecutor(max_workers=jobs) as pool:
            return [failed for failed in pool.map(attempt, enumerate(headers)) if failed]


def added_lines(patch):
    result = {}
    path = ""
    line = left = 0
    for row in patch.split("\n"):
        hunk = re.match(r"^@@ -\S+ \+(\d+)(?:,(\d+))?", row)
        if hunk:
            line, left = int(hunk.group(1)), int(hunk.group(2) or 1)
        elif not left and row.startswith("+++ "):
            path = row[6:] if row.startswith("+++ b/") else ""
        elif left and row.startswith(("+", " ")):
            if row.startswith("+") and path:
                result.setdefault(path, set()).add(line)
            line += 1
            left -= 1
    return result


def main():
    parser = argparse.ArgumentParser(description="Checks that rpcs3/Emu/PBD/core stands without the emulator.")
    parser.add_argument("--compile", action="store_true", help="also compile every core header on its own (needs cl)")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1, help="compiles to run at once")
    parser.add_argument("--compiler", default="cl", help="MSVC-compatible compiler front-end, including clang-cl")
    parser.add_argument("--strict", action="store_true", help="use /W4 /WX /permissive- for standalone header checks")
    parser.add_argument("--changed", help="also check new integration lines against the supplied Git revision")
    arguments = parser.parse_args()
    try:
        root = Path(subprocess.run(["git", "rev-parse", "--show-toplevel"], check=True, capture_output=True, text=True,
                                   encoding="utf-8").stdout.strip())
        listed = subprocess.run(["git", "-C", str(root), "ls-files"], check=True, capture_output=True, text=True,
                                encoding="utf-8").stdout
    except (OSError, subprocess.CalledProcessError) as error:
        print(error, file=sys.stderr)
        return 2
    tracked = set(listed.splitlines())
    core = sorted(name for name in tracked if name.startswith(CORE) and CPP.search(name))
    total = 0
    for path in core:
        text = (root / path).read_text(encoding="utf-8", errors="replace")
        for line, written in findings(tracked, path, text):
            print(f"{path}:{line}: includes {written}, which is outside core")
            total += 1
        for line, what in uses(text):
            print(f"{path}:{line}: uses {what}, which only the emulator declares")
            total += 1
    sources = {path: (root / path).read_text(encoding="utf-8", errors="replace")
               for path in sorted(tracked) if path.startswith(EMULATOR) and CPP.search(path)}
    table = (root / ENDS).read_text(encoding="utf-8") if (root / ENDS).is_file() else ""
    for path, line, what in end_findings(sources, table):
        print(f"{path}:{line}: {what}")
        total += 1
    production = sorted(name for name in tracked if name.startswith("rpcs3/") and CPP.search(name) and "pbd" in name.lower())
    for path in production:
        text = (root / path).read_text(encoding="utf-8", errors="replace")
        for line, what in platform_findings(path, text):
            print(f"{path}:{line}: {what} outside a platform adapter")
            total += 1
    if arguments.changed:
        try:
            patch = subprocess.run(["git", "diff", "--unified=0", arguments.changed, "--", "rpcs3"], cwd=root,
                                   check=True, capture_output=True, text=True, encoding="utf-8").stdout
        except subprocess.CalledProcessError as error:
            print("The supplied platform-check base needs available Git history: " + error.stderr.strip(), file=sys.stderr)
            return 2
        for path, lines in added_lines(patch).items():
            if path in production or path not in tracked or not CPP.search(path):
                continue
            text = (root / path).read_text(encoding="utf-8", errors="replace")
            for line, what in platform_findings(path, text):
                if line in lines:
                    print(f"{path}:{line}: {what} in a new integration line outside an adapter")
                    total += 1
    if arguments.compile:
        headers = [path for path in core if path.endswith((".h", ".hpp"))]
        try:
            failed = compile_alone(root, headers, max(1, arguments.jobs), arguments.compiler, arguments.strict)
        except OSError as error:
            print(error, file=sys.stderr)
            return 2
        for header, errors in failed:
            print(f"{header}: does not compile on its own")
            for line in errors:
                print(f"    {line}")
        print(f"{len(headers)} core headers compiled alone: {len(failed)} failed")
        total += len(failed)
    print(f"{len(core)} files under {CORE}: {total} findings")
    return 1 if total else 0


if __name__ == "__main__":
    sys.exit(main())
