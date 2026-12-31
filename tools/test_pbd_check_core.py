import unittest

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

    def test_only_live_directives_count_in_both_include_checks(self):
        text = ('/*\n#include "Emu/System.h"\n#include <windows.h>\n*/\n'
                'auto sample = R"cpp(\n#include "stdafx.h"\n#include <io.h>\n)cpp";\n'
                '/* real */ #include "Emu/System.h"\n#include /* host */ <windows.h>\n')
        self.assertEqual(self.inspect(text), [(9, "Emu/System.h")])
        self.assertEqual(checker.platform_findings(PATH, text), [(10, "Windows-only header windows.h")])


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
        self.assertEqual(checker.platform_findings("rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_session.h", text),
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

    def test_integration_methods_do_not_mask_real_windows_services(self):
        text = ('void XAudio2Backend::SetWriteCallback(std::function<u32(u32, void*)> cb) {}\n'
                'const auto& GetHookHits() const { return m_hook_hits; }\n'
                'SetContinuousMode(true);\nGetLastError();\nSetEvent(handle);\n')
        self.assertEqual(checker.platform_findings("rpcs3/Emu/System.cpp", text),
                         [(4, "Windows-only call GetLastError"), (5, "Windows-only call SetEvent")])

    def test_portable_registration_translation_and_vulkan_are_not_windows(self):
        text = ("REG_HIDDEN_FUNC(cell, entry);\nRegStore(x);\nRegLoad(x);\n"
                "PROCESS_CMD(op);\nauto format = VK_FORMAT_B8G8R8A8_UNORM;\nRegCloseKey(key);\n")
        self.assertEqual(checker.platform_findings(PATH, text), [(6, "Windows-only call RegCloseKey")])


class SessionEnds(unittest.TestCase):
    TABLE = "| Name | What happened | Why |\n| --- | --- | --- |\n| `lost_peer` `bad_tick` | x | y |\n"
    PATH = "rpcs3/Emu/PBD/emulator/peer/a.cpp"

    def test_listed_names_and_an_ordinary_finish_are_clean(self):
        code = 'end_at_guard("lost_peer");\npeer.fault = "bad_tick";\nfinish(user_stopped);\n'
        self.assertEqual(checker.end_findings({self.PATH: code}, self.TABLE), [])

    def test_an_unlisted_name_and_a_name_the_code_lost_are_findings(self):
        code = 'end_at_guard(engine, match, "lost_peer");\n// end_at_guard("in_a_comment");\nfail("new_guard");\n'
        self.assertEqual(checker.end_findings({self.PATH: code}, self.TABLE), [
            (checker.ENDS, 3, "lists bad_tick, which the code no longer has"),
            (self.PATH, 3, f"ends as new_guard, which {checker.ENDS} does not list")])

    def test_a_guard_end_without_the_helper_is_a_finding(self):
        code = ('finish(guard_failed);\nfinish(stopped ? user_stopped : guard_failed);\n'
                'engine.guard_failure.store(name);\n"lost_peer" "bad_tick";\n')
        self.assertEqual([line for _, line, _ in checker.end_findings({self.PATH: code}, self.TABLE)], [1, 2, 3])

    def test_examples_and_comment_markers_in_literals_do_not_change_live_guards(self):
        code = ('auto example = R"cpp(fail("example");\nfinish(guard_failed);)cpp";\n'
                'log("finish(guard_failed);");\n'
                'log("https://example.org"); fail("real_failure");\n'
                'log("/*"); fail("lost_peer"); /* fail("example"); */\n'
                'peer.fault = "bad_tick";\n')
        self.assertEqual(checker.end_findings({self.PATH: code}, self.TABLE), [
            (self.PATH, 4, f"ends as real_failure, which {checker.ENDS} does not list")])

    def test_legacy_replay_parser_passes_its_error_to_setup(self):
        path = checker.CORE + "input/pbd_input_script_format.cpp"
        code = 'out.error = "bad_tick";\nout.error = "new_row_error";\n'
        other = 'out.error = "display_only";\nfail("lost_peer");\n'
        self.assertEqual(checker.end_findings({path: code, self.PATH: other}, self.TABLE), [
            (path, 2, f"ends as new_row_error, which {checker.ENDS} does not list")])

    def test_only_setup_refusals_are_names_even_inside_conditions(self):
        path = checker.CORE + "match/pbd_match_settings.cpp"
        code = ('require(mode == "display");\n'
                'if (require(all([] { return flag("PBD_TEST"); }), "bad_address")) {}\n'
                'optional_number("PBD_DELAY", "bad_delay");\nreturn "bad_seat";\n')
        other = ('named_boundary(engine, "PBD_TEST", "bad_index");\n'
                 'required_u32(input, "PBD_TEST", 8, "missing", "invalid");\n'
                 'require(ok, error ? error : "lost_peer");\nfail("bad_tick");\n')
        found = checker.end_findings({path: code, self.PATH: other}, self.TABLE)
        self.assertCountEqual([(line, what.split(",")[0]) for _, line, what in found], [
            (2, "ends as bad_address"), (3, "ends as bad_delay"), (4, "ends as bad_seat"),
            (1, "ends as bad_index"), (2, "ends as missing"), (2, "ends as invalid")])

    def test_an_example_cannot_keep_a_removed_reason_in_the_table(self):
        code = 'auto example = R"(fail("lost_peer");)";\nfail("bad_tick");\n'
        self.assertEqual(checker.end_findings({self.PATH: code}, self.TABLE), [
            (checker.ENDS, 3, "lists lost_peer, which the code no longer has")])

    def test_an_unrelated_expiry_does_not_take_the_next_string_as_a_reason(self):
        code = ('if (expired(now)) return "display_status";\n'
                'if (waiting.expired(limit, "lost_peer", ready)) return;\n'
                'wait_timeout(start, choose(a, b), credit, "missing_timeout", clock());\n'
                'fail("bad_tick");\n')
        self.assertEqual(checker.end_findings({self.PATH: code}, self.TABLE), [
            (self.PATH, 3, f"ends as missing_timeout, which {checker.ENDS} does not list")])

    def test_names_passed_on_in_variables_and_mixed_case_names_are_seen(self):
        code = ('const char* wait_reason(int outcome)\n\t{\n\t\tswitch (outcome)\n\t\t{\n'
                '\t\tdefault: return "new_wait";\n\t\t}\n\t}\n'
                'throw update_script_error{"new_tape", "A sentence."};\n'
                'require(ok, "missing_TAPE");\n"lost_peer" "bad_tick";\n')
        found = [what for path, _, what in checker.end_findings({self.PATH: code}, self.TABLE) if path == self.PATH]
        self.assertEqual(sorted(what.split(",")[0] for what in found),
                         ["ends as missing_TAPE", "ends as missing_TAPE", "ends as new_tape", "ends as new_wait"])


class IntegrationLines(unittest.TestCase):
    def test_added_increments_do_not_change_the_path(self):
        patch = "+++ b/a.cpp\n@@ -0,0 +1,2 @@\n+++ counter;\n+next();\n"
        self.assertEqual(checker.added_lines(patch), {"a.cpp": {1, 2}})

    def test_only_added_new_file_lines_are_selected(self):
        patch = "+++ b/rpcs3/main.cpp\n@@ -5,2 +5,3 @@\n-old();\n+CreateThread();\n same();\n+other();\n"
        self.assertEqual(checker.added_lines(patch), {"rpcs3/main.cpp": {5, 7}})

    def test_a_deleted_file_header_does_not_add_a_line_to_the_previous_file(self):
        patch = "+++ b/rpcs3/main.cpp\n@@ -1 +1 @@\n-old();\n+new();\n" \
                "diff --git a/rpcs3/gone.cpp b/rpcs3/gone.cpp\n--- a/rpcs3/gone.cpp\n+++ /dev/null\n@@ -1 +0,0 @@\n-deleted();\n"
        self.assertEqual(checker.added_lines(patch), {"rpcs3/main.cpp": {1}})


if __name__ == "__main__":
    unittest.main()
