"""Summarize the Windows SDK uses in the fork's production code by service area."""
import argparse
import re
import subprocess
from pathlib import Path

import pbd_check_core as core

CALL = re.compile(r"\b(?:Get|Set|Create|Open|Close|Register|Unregister|Enum|Is|Post|Send|Wait|Cancel|Query|Move|Delete|Read|Write|Find|Attach|Bring|Show|Destroy|Def|Call|Msg|Peek|Dispatch|Translate|Load|Free|Virtual|SH|MF|Co|WSA|Rtl|BCrypt|D3D)[A-Z]\w*\s*\(|\b(?:ioctlsocket|closesocket|_wfopen|_wgetenv|_wputenv_s|_commit|_fileno|gmtime_s)\s*\(")
TYPES = re.compile(r"\b(?:HANDLE|HWND|HRESULT|DWORD|WORD|BYTE|BOOL|UINT|LONG|LONGLONG|ULONG|ULONG_PTR|USHORT|SHORT|NTSTATUS|UINT_PTR|LONG_PTR|LPVOID|LPCVOID|LPWSTR|LPCWSTR|LPSTR|LPCSTR|PWSTR|WCHAR|HMODULE|HICON|HCURSOR|HBRUSH|HDC|HBITMAP|HGDIOBJ|HHOOK|SOCKET|WSADATA|OVERLAPPED|HMONITOR|HINSTANCE|HKL|HKEY|LRESULT|WPARAM|LPARAM|RAWINPUT|RAWINPUTDEVICE|POINT|RECT|SIZE|MSG|WNDPROC|WNDCLASS(?:EX)?[AW]?|WINDOWPLACEMENT|WINDOWPOS|BITMAPINFO(?:HEADER)?|BLENDFUNCTION|PROCESSENTRY32[AW]?|THREADENTRY32|MINMAXINFO|MONITORINFO(?:EX[AW])?|DISPLAY_DEVICE[AW]?|FILETIME|LARGE_INTEGER|ULARGE_INTEGER|SYSTEM_INFO|MEMORY_BASIC_INFORMATION|EXCEPTION_POINTERS|OSVERSIONINFOEXW|GUID|IMF\w+|ID3D\w+|IDXGI\w+|IMMDevice\w*|IAudioSession\w*|ISimpleAudioVolume)\b")
COM_CALL = re.compile(r"(?:->|\.)\s*(?:Activate|ActivateObject|AddBuffer|AllocateSample|As|Attach|ConvertToContiguousBuffer|CopySubresourceRegion|Flush|Get|InitializeSampleAllocatorEx|Item|Lock|Map|ProcessInput|ProcessMessage|ProcessOutput|Release|Reset|ResetDevice|Shutdown|UninitializeSampleAllocator|Unlock|Unmap)\s*\(")
SDK_SYMBOL = re.compile(r"\b(?:(?:ERROR|FILE|GENERIC|MOVEFILE|PAGE|MEM|WM|WS|SW|SWP|GW|GWL|GWLP|GA|DPI|PROCESS|THREAD|TH32CS|WAIT|DWM|DWMWA|MF|MFT|D3D|D3D11|DXGI|REG|KEY|RID|RIDEV|RI|RIM|MAPVK|MONITOR|CF|BI|SRCCOPY|DISP|ENUM|CP|SND|AUDCLNT|CLSCTX|STGM|DIB|AC|ULW|SPI|PM|E|CS|SM|IDC|IDI|HT|SC|WA|HKEY|EVENT|WINEVENT|OBJID|WPF|PIPE|TOKEN|SECURITY|SE|DACL|SDDL)_[A-Z0-9_]+|(?:MF|MFT|D3D|DXGI)[A-Z_]\w*|(?:IID|CLSID)_[A-Za-z0-9_]+|INVALID_HANDLE_VALUE|INVALID_SOCKET|SOCKET_ERROR|INFINITE|WINAPI|CALLBACK|STDMETHODCALLTYPE|TRUE|FALSE|S_OK|S_FALSE|FAILED|SUCCEEDED|IID_PPV_ARGS|MAKEWORD|GET_X_LPARAM|GET_Y_LPARAM|GET_WHEEL_DELTA_WPARAM)\b")
WINDOWS_KEYS = re.compile(r"\bVK_(?:[LRM]BUTTON|XBUTTON[12]|CANCEL|BACK|TAB|CLEAR|RETURN|SHIFT|CONTROL|MENU|PAUSE|CAPITAL|ESCAPE|SPACE|PRIOR|NEXT|END|HOME|LEFT|UP|RIGHT|DOWN|SELECT|PRINT|EXECUTE|SNAPSHOT|INSERT|DELETE|HELP|[LR]WIN|APPS|SLEEP|NUMPAD[0-9]|MULTIPLY|ADD|SEPARATOR|SUBTRACT|DECIMAL|DIVIDE|F(?:[1-9]|1[0-9]|2[0-4])|NUMLOCK|SCROLL|[LR](?:SHIFT|CONTROL|MENU)|BROWSER_[A-Z_]+|VOLUME_[A-Z_]+|MEDIA_[A-Z_]+|LAUNCH_[A-Z_]+|OEM_[A-Z0-9_]+|PACKET)\b")
NOT_NATIVE = {'PROCESS_CMD','REG_HIDDEN_FUNC','REG_HIDDEN_FUNC_PURE','GetEmulationIdentifier','GetTitleID','GetInfo','GetPads','GetHandler','IsVsh','IsRunning','IsStopped','CallFromMainThread','GetUsrId','GetExecutableHash','SetForceBoot','IsPaused'}
HOOK_CALL = re.compile(r"\b(?:CommandLineToArgvW|GetCommandLineW|CreateMasteringVoice|GetModuleFileName|GetAwarenessFromDpiAwarenessContext|GetClientRect|IsWindowVisible|GetDpiForWindow|GetWindowDpiAwarenessContext|GetThreadDpiAwarenessContext)\s*\(")

# Service areas in classification order: the first rule that matches a path names its area. The note says why the
# area keeps native calls instead of a portable upstream helper.
AREAS = (
    ("Environment", ("pbd_environment",),
     "Wide CRT environment reads and writes keep Unicode values exact."),
    ("Files", ("pbd_file_host", "pbd_diagnostic_file"),
     "Exclusive publication, sharing, write-through replacement and partial-I/O results differ from `fs::file`."),
    ("Peer sockets and key pipe", ("peer",),
     "Socket ownership, startup order, arrival timestamps and bounded stop are part of the peer protocol."),
    ("Clips", ("clip",),
     "Hardware encoding, device surfaces and hot-key ownership have no upstream service."),
    ("Audio identity", ("audio",),
     "Mixer grouping and endpoint names come from the Windows audio session API."),
    ("Host", ("pbd_host", "pbd_owner_timeline"),
     "Host detection, CPU accounting and page-protection faults have no upstream equivalent."),
    ("Window and input", ("raw_keyboard", "game_host", "/qt/", "controller_backend"),
     "Window parenting, raw keyboard, layout and lifetime need more than Qt and SDL expose."),
    ("Other PBD code", ("",),
     "Small native helpers: socket errors, parent-process watch, setup exit and Qt shell window flags."),
)
UPSTREAM = ("Upstream integration", "Lines the fork adds to upstream files, each behind its platform guard.")
NOTES = {name: note for name, _, note in AREAS} | {UPSTREAM[0]: UPSTREAM[1]}
ORDER = [name for name, _, _ in AREAS] + [UPSTREAM[0]]


def area(path, own):
    if not own:
        return UPSTREAM[0]
    return next(name for name, markers, _ in AREAS if any(marker in path for marker in markers))


def hook_lines(root):
    patch = subprocess.check_output(["git", "diff", "--unified=0", "47599599a4cea37f350eb0936d7c5e4de6f7bf57", "--", "rpcs3"],
                                    cwd=root, text=True, encoding="utf-8")
    return core.added_lines(patch)


def inventory(root):
    """One row per source line: (path, line, symbols, area)."""
    files = subprocess.check_output(["git", "ls-files", "rpcs3"], cwd=root, text=True, encoding="utf-8").splitlines()
    rows = []
    added = hook_lines(root)
    for path in files:
        if not core.CPP.search(path) or "/tests/" in path:
            continue
        own = "pbd" in path.lower() or path.endswith("WindowsAudioSessionIdentity.h")
        if not own and path not in added:
            continue
        text = (root / path).read_text(encoding="utf-8")
        by_line = {}
        for m in core.INCLUDE.finditer(text):
            name = m.group(1) or m.group(2)
            if core.WINDOWS_HEADERS.fullmatch(name):
                by_line.setdefault(text.count("\n", 0, m.start()) + 1, set()).add("include " + name)
        code = core.code_only(text)
        patterns = ((CALL, core.WINDOWS_NATIVE_CALLS, TYPES, COM_CALL, SDK_SYMBOL, WINDOWS_KEYS) if own else
                    (core.WINDOWS_CALLS, core.WINDOWS_NATIVE_CALLS, HOOK_CALL, TYPES, SDK_SYMBOL, WINDOWS_KEYS))
        for pattern in patterns:
            for m in pattern.finditer(code):
                name = m.group(0).rstrip(" (")
                if name in NOT_NATIVE:
                    continue
                by_line.setdefault(code.count("\n", 0, m.start()) + 1, set()).add(name)
        for line, names in sorted(by_line.items()):
            if not own and line not in added[path]:
                continue
            rows.append((path, line, ", ".join(sorted(names)), area(path, own)))
    return rows


def render(rows):
    counts = {}
    for path, _, _, name in rows:
        key = (name, path.rsplit("/", 1)[0])
        counts[key] = counts.get(key, 0) + 1
    lines = [
        "# Windows dependencies\n\n",
        "Sites in the fork's production code, and in the lines it adds to upstream files, that use a Windows header, "
        "call, type or SDK constant. Several symbols on one line count as one site. "
        "Regenerate with `python tools/pbd_platform_dependencies.py`.\n\n",
        "| Area | Directory | Sites | Why it stays native |\n",
        "|---|---|---|---|\n",
    ]
    shown = set()
    for name, directory in sorted(counts, key=lambda key: (ORDER.index(key[0]), key[1])):
        note = "" if name in shown else NOTES[name]
        shown.add(name)
        lines.append(f"| {name} | `{directory}` | {counts[name, directory]} | {note} |\n")
    lines.append(f"| Total | | {len(rows)} | |\n")
    return "".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="compare docs/platform-dependencies.md without writing it")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    rows = inventory(root)
    output = root / "docs/platform-dependencies.md"
    expected = render(rows)
    if args.check:
        if not output.exists() or output.read_text(encoding="utf-8") != expected:
            print("docs/platform-dependencies.md is out of date; regenerate it.")
            return 1
    else:
        output.write_text(expected, encoding="utf-8", newline="\n")
    print(f"{len(rows)} Windows dependency sites")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
