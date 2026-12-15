import unittest
from pathlib import Path
import tempfile
from unittest.mock import patch

import pbd_platform_dependencies as dependencies

import pbd_check_core as checker

TRACKED = {
    "rpcs3/Emu/PBD/core/peer/pbd_peer_message.h",
    "rpcs3/Emu/PBD/core/peer/pbd_peer_auth.h",
    "rpcs3/Emu/PBD/core/util/pbd_json.h",
    "rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session.h",
    "rpcs3/Emu/Memory/vm.h",
    "rpcs3/Emu/System.h",
    "rpcs3/util/types.hpp",
    "rpcs3/util/logs.hpp",
    "rpcs3/stdafx.h",
}
PATH = "rpcs3/Emu/PBD/core/peer/pbd_peer_auth.h"


class CoreIncludes(unittest.TestCase):
    def inspect(self, text):
        return checker.findings(TRACKED, PATH, text)

    def test_core_the_standard_library_and_libraries_are_allowed(self):
        self.assertEqual(self.inspect('#include "pbd_peer_message.h"\n'
                                      '#include "Emu/PBD/core/util/pbd_json.h"\n'
                                      '#include "../util/pbd_json.h"\n'
                                      '#include "util/types.hpp"\n'
                                      '#include "../../../../../3rdparty/zstd/zstd/lib/zstd.h"\n'
                                      '#include "png.h"\n'
                                      '#include <vector>\n'
                                      '#include <winsock2.h>\n'
                                      '#include <sys/socket.h>\n'), [])

    def test_emulator_headers_are_findings_with_their_lines(self):
        self.assertEqual(self.inspect('#include <vector>\n'
                                      '#include "Emu/Memory/vm.h"\n'
                                      '\t#  include "stdafx.h"\n'
                                      '#include <Emu/System.h>\n'
                                      '#include "util/logs.hpp"\n'),
                         [(2, "Emu/Memory/vm.h"), (3, "stdafx.h"), (4, "Emu/System.h"), (5, "util/logs.hpp")])

    def test_the_emulator_half_is_outside_core_however_it_is_written(self):
        self.assertEqual(self.inspect('#include "Emu/PBD/emulator/rollback/pbd_rollback_session.h"\n'
                                      '#include "../../emulator/rollback/pbd_rollback_session.h"\n'),
                         [(1, "Emu/PBD/emulator/rollback/pbd_rollback_session.h"),
                          (2, "../../emulator/rollback/pbd_rollback_session.h")])

    def test_an_include_in_a_comment_is_not_an_include(self):
        self.assertEqual(self.inspect('// #include "Emu/System.h"\nconst char* text = "#include \\"Emu/System.h\\"";\n'), [])


class EmulatorNames(unittest.TestCase):
    def test_a_name_of_the_emulator_is_a_finding_at_its_first_use(self):
        self.assertEqual(checker.uses('#include <vector>\n'
                                      'struct pbd::rollback_session::steps : boundary_call\n'
                                      '{\n'
                                      '\tbool run() { return vm::check_addr(0) && Emu.IsRunning() && vm::check_addr(4); }\n'
                                      '};\n'),
                         [(2, "a member of the rollback session object"), (4, "guest memory (vm::)"),
                          (4, "the system object (Emu.)")])
        self.assertEqual(checker.uses('class ppu_thread;\nvoid f() { pbd_session_log.error("x"); fs::file out; }\n'),
                         [(1, "an emulator thread"), (2, "RPCS3's file utilities (fs::)"), (2, "an RPCS3 log channel")])

    def test_a_name_in_a_comment_or_a_string_is_not_a_use(self):
        self.assertEqual(checker.uses('// vm::read32 would need the emulator\n'
                                      '/* Emu.Pause()\n   g_cfg */\n'
                                      'const char* text = "rsx::thread \\" vm::g_base_addr";\n'
                                      'const char* raw = R"x(fs::file)x";\n'), [])

    def test_code_after_a_digit_separator_is_still_read(self):
        self.assertEqual(checker.uses("constexpr int rate = 48'000; auto base = vm::g_base_addr; char c = 'x';\n"),
                         [(1, "guest memory (vm::)")])

    def test_a_namespace_of_the_files_own_is_not_the_emulators(self):
        self.assertEqual(checker.uses('namespace pad { constexpr int circle = 1; }\n'
                                      'int f(int down) { return down & pad::circle; }\n'
                                      'namespace fs = std::filesystem;\n'
                                      'fs::path g();\n'
                                      'std::filesystem::path h();\n'), [])
        self.assertEqual(checker.uses('void f() { std::lock_guard lock(pad::g_pad_mutex); }\n'),
                         [(1, "the pad thread (pad::)")])

    def test_a_blanked_file_keeps_its_lines(self):
        text = 'int a; // one\n/* two\nthree */ int b;\n'
        self.assertEqual(checker.code_only(text).count("\n"), text.count("\n"))
        self.assertEqual(checker.code_only(text).splitlines()[2].strip(), "int b;")


class CompiledAlone(unittest.TestCase):
    def test_a_header_is_included_by_its_path_from_the_source_root(self):
        self.assertEqual(checker.unit("rpcs3/Emu/PBD/core/util/pbd_json.h"), '#include "Emu/PBD/core/util/pbd_json.h"\n')


class PlatformServices(unittest.TestCase):
    def test_guarded_windows_headers_and_calls_still_require_an_adapter(self):
        text = '#ifdef _WIN32\n#include <Windows.h>\nCreateFileW(path);\n#endif\n'
        self.assertEqual(checker.platform_findings(PATH, text), [(2, "Windows-only header Windows.h"), (3, "Windows-only call CreateFileW")])
        self.assertEqual(checker.platform_findings("rpcs3/Input/pbd_new.cpp", text), checker.platform_findings(PATH, text))

    def test_adapters_are_allowed_and_comments_are_not_calls(self):
        text = '#include <winsock2.h>\nWSAStartup();\n'
        self.assertEqual(checker.platform_findings("rpcs3/Emu/PBD/platform/windows/socket.cpp", text), [])
        self.assertEqual(checker.platform_findings("rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session_common.h", text),
                         [(1, "Windows-only header winsock2.h"), (2, "Windows-only call WSAStartup")])
        self.assertEqual(checker.platform_findings("rpcs3/Emu/PBD/emulator/peer/socket.cpp", text),
                         [(1, "Windows-only header winsock2.h"), (2, "Windows-only call WSAStartup")])
        self.assertEqual(checker.platform_findings(PATH, '// CreateFileW(x);\nconst char* s = "CloseHandle(x)";\n'), [])


    def test_gdi_registry_and_named_pipe_services_require_an_adapter(self):
        text = '#include <dwmapi.h>\nRegCloseKey(key);\nConnectNamedPipe(pipe, nullptr);\nFlushFileBuffers(file);\n'
        self.assertEqual(checker.platform_findings(PATH, text),
                         [(1, "Windows-only header dwmapi.h"), (2, "Windows-only call RegCloseKey"),
                          (3, "Windows-only call ConnectNamedPipe"), (4, "Windows-only call FlushFileBuffers")])


    def test_native_process_accounting_requires_an_adapter(self):
        text = 'K32GetProcessMemoryInfo(process, info, size);\nThread32First(snapshot, entry);\nThread32Next(snapshot, entry);\n'
        self.assertEqual(checker.platform_findings(PATH, text),
                         [(1, "Windows-only call K32GetProcessMemoryInfo"), (2, "Windows-only call Thread32First"),
                          (3, "Windows-only call Thread32Next")])

    def test_emulator_methods_named_like_windows_calls_are_not_findings(self):
        text = 'if (GetTitleID() != id) {}\nauto pads = GetPads();\nGetModuleFileNameW(nullptr, path, size);\n'
        self.assertEqual(checker.platform_findings(PATH, text), [(3, "Windows-only call GetModuleFileNameW")])


class NativeInventory(unittest.TestCase):
    def test_portable_registration_translation_and_vulkan_are_not_windows(self):
        source = ("REG_HIDDEN_FUNC(cell, entry);\nRegStore(x);\nRegLoad(x);\n"
                  "PROCESS_CMD(op);\nauto format = VK_FORMAT_B8G8R8A8_UNORM;\n"
                  "RegCloseKey(key);\nauto key = VK_F1;\n")
        self.assertEqual(checker.platform_findings(PATH, source), [(6, "Windows-only call RegCloseKey")])
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            name = "rpcs3/Emu/PBD/platform/sample.cpp"
            target = root / name
            target.parent.mkdir(parents=True)
            target.write_text(source, encoding="utf-8")
            with patch.object(dependencies.subprocess, "check_output", return_value=name + "\n"), \
                    patch.object(dependencies, "hook_lines", return_value={}):
                rows = dependencies.inventory(root)
            self.assertEqual([(line, names) for _, line, names, _ in rows], [(6, "RegCloseKey"), (7, "VK_F1")])


class IntegrationLines(unittest.TestCase):
    def test_only_added_new_file_lines_are_selected(self):
        patch = "+++ b/rpcs3/main.cpp\n@@ -5,2 +5,3 @@\n-old();\n+CreateThread();\n same();\n+other();\n"
        self.assertEqual(checker.added_lines(patch), {"rpcs3/main.cpp": {5, 7}})

    def test_a_deleted_file_header_does_not_add_a_line_to_the_previous_file(self):
        patch = "+++ b/rpcs3/main.cpp\n@@ -1 +1 @@\n-old();\n+new();\n" \
                "diff --git a/rpcs3/gone.cpp b/rpcs3/gone.cpp\n--- a/rpcs3/gone.cpp\n+++ /dev/null\n@@ -1 +0,0 @@\n-deleted();\n"
        self.assertEqual(checker.added_lines(patch), {"rpcs3/main.cpp": {1}})


if __name__ == "__main__":
    unittest.main()
