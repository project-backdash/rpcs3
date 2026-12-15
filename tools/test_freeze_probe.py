from pathlib import Path
import unittest
import os
import shutil
import subprocess
import tempfile
ROOT = Path(__file__).resolve().parents[1]
def source(path):
    text = (ROOT / path).read_text(encoding="utf-8")
    if path.endswith("pbd_session_record_writer.h"):
        health = (ROOT / "rpcs3/Emu/PBD/emulator/session/pbd_session_record_health.inc").read_text(encoding="utf-8")
        text = text.replace('#include "pbd_session_record_health.inc"', health)
    return text
class FreezeProbe(unittest.TestCase):
    maxDiff = 800
    def test_runtime_held_health_lock(self):
        self.compile_test("freeze_health_test.cpp")

    def test_health_reads_do_not_block_probe(self):
        text = source('rpcs3/Emu/PBD/emulator/session/pbd_session_record_writer.h')
        self.assertNotIn('data.network.traffic()', text)
        self.assertNotIn('data.network.get()', text)
        self.assertIn('data.network.try_traffic()', text)
        self.assertIn('data.network.try_get()', text)
        self.assertIn('network health unavailable: lock busy', text)

    def test_runtime_rematch_stall(self):
        self.compile_test("freeze_rematch_test.cpp")

    def test_rematch_stall_wiring(self):
        config = source('rpcs3/Emu/PBD/emulator/game/pbd_function_hook_configuration.cpp')
        self.assertIn('env_text("PBD_TEST_FREEZE_REMATCH")', config)
        text = source('rpcs3/Emu/PBD/emulator/game/pbd_function_hook_dispatch.cpp')
        body = text.split('std::optional<hook_action> hook_event::vs_gate()', 1)[1].split('void hook_event::record_event()', 1)[0]
        stall = text.split('bool stall_rematch(ppu_thread& ppu, bool rematch_init, bool replay)', 1)[1].split('#endif', 1)[0]
        self.assertIn('rematch_freeze.take(rematch_init, !replay && !pbd::practice::native::in_native_call())', stall)
        self.assertLess(body.index('if (!pinned)'), body.index('stall_rematch(ppu, rematch_init, replay)'))
        self.assertIn('std::chrono::milliseconds(pbd::freeze_probe::rematch_stall::milliseconds)', stall)
        self.assertIn('vm::temporary_unlock(ppu)', stall)
        self.assertNotIn('end_callback', body + stall)

    def test_runtime_held_locks(self):
        self.compile_test("freeze_lock_test.cpp")

    def test_census_lock_contract(self):
        text = source('rpcs3/Emu/PBD/emulator/session/pbd_freeze_threads.h')
        self.assertEqual(text.count('idm::select<'), text.count('}, idm::unlocked);'))
        self.assertNotIn('get_unlocked<', text)
        self.assertIn('try_reader(id_manager::g_mutex)', text)
        self.assertIn('lock_busy', text)
        writer = source('rpcs3/Emu/PBD/emulator/session/pbd_session_record_writer.h').split('void dump_freeze(', 1)[1]
        self.assertNotIn('vm::try_access(', writer)
        self.assertIn('vm::try_read_nonblocking(', writer)
        self.assertIn('facts.waiters < 256', writer)

    def test_runtime_trigger_and_slot(self):
        self.compile_test("freeze_probe_test.cpp")

    def test_runtime_stuck_thread_external_read(self):
        self.compile_test("freeze_external_test.cpp")

    def windows_environment(self):
        if shutil.which("cl") and os.environ.get("INCLUDE"):
            return os.environ.copy()
        roots = [Path("C:/Program Files/Microsoft Visual Studio"), Path("C:/Program Files (x86)/Microsoft Visual Studio")]
        scripts = [p for root in roots if root.exists() for p in root.glob("*/*/VC/Auxiliary/Build/vcvars64.bat")]
        self.assertTrue(scripts, "Run from a Visual Studio x64 developer prompt")
        setup = subprocess.run('cmd /d /s /c "call "' + str(scripts[0]) + '" >nul && set"', capture_output=True, text=True, check=True)
        env = {}
        for line in setup.stdout.splitlines():
            key, sep, value = line.partition("=")
            if sep and key:
                env[key.upper()] = value
        return env

    def compile_test(self, filename):
        source_file = ROOT / "rpcs3/tests/pbd" / filename
        include = ROOT / "rpcs3"
        with tempfile.TemporaryDirectory(prefix="freeze-unit-") as temp:
            if os.name == "nt":
                env = self.windows_environment()
                compiler = shutil.which("cl", path=env["PATH"])
                self.assertIsNotNone(compiler, "Missing MSVC compiler")
                binary = Path(temp) / "freeze.exe"
                command = [compiler, "/nologo", "/std:c++20", "/EHsc", "/W4", "/O2",
                           "/UNDEBUG", f"/I{include}", source_file, f"/Fe:{binary}"]
            else:
                env = os.environ.copy()
                binary = Path(temp) / "freeze"
                command = [env.get("CXX", "c++"), "-std=c++20", "-O2", "-pthread",
                           "-UNDEBUG", "-I", include, source_file, "-o", binary]
            result = subprocess.run(command, cwd=temp, env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([str(binary)], cwd=temp, capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            print(result.stdout.strip())

    def test_player_trigger_and_refresh(self):
        text = source('rpcs3/Emu/PBD/emulator/session/pbd_session_record_writer.h')
        self.assertNotIn('measurement::enabled() && !freeze_dumped', text)
        self.assertNotIn('measurement::enabled() && now >= diagnostic_next_ns', text)
    def test_boundary_publication_without_mutex_or_measurement(self):
        text = source('rpcs3/Emu/PBD/emulator/rollback/pbd_rollback_engine.h')
        body = text.split('void end_callback() noexcept', 1)[1].split('bool practice_resume_settling', 1)[0]
        self.assertNotIn('measurement::enabled()', body)
        self.assertNotIn('unique_lock', body)
        self.assertIn('boundary_slot.publish(', body)
    def test_cold_record_is_connected(self):
        text = source('rpcs3/Emu/PBD/emulator/session/pbd_session_record_writer.h')
        cold = text.split('void dump_freeze(', 1)[1]
        self.assertIn('thread_records()', cold)
        self.assertIn('scene_records()', cold)
        self.assertNotIn('thread_records()', text.split('void dump_freeze(', 1)[0])
    def test_each_stall_appends_its_record_to_one_file(self):
        text = source('rpcs3/Emu/PBD/emulator/session/pbd_session_record_writer.h')
        members, cold = text.split('void dump_freeze(', 1)
        cold = cold.split('static std::string scene_records()', 1)[0]
        self.assertIn('pbd::diagnostic_output freeze_file;', members)
        self.assertRegex(members, r'if \(freeze_stalls\.take\(freeze_quiet\.held\(\), quiet_from, now_ns\)\)\s+dump_freeze\(now_ns, last\);')
        # Opening again with fs::rewrite would erase the records of earlier stalls.
        self.assertEqual(text.count('freeze_file.open('), 1)
        self.assertRegex(cold, r'if \(!freeze_file && !freeze_file\.stopped\(\)\)\s*\{[^}]*freeze_file\.open\(')
        self.assertIn('freeze_file.write(text.data(), text.size())', cold)
        self.assertNotIn('diagnostic_output', cold)
    def test_capture_requests_bounded_owner_publication(self):
        text = source('rpcs3/Emu/PBD/emulator/session/pbd_freeze_threads.h')
        self.assertNotIn('read_ppu_outside(', text)
        self.assertIn('row.snapshot->request()', text)
        self.assertIn('milliseconds(10)', text)
        self.assertNotIn('(*row.thread)(', text)
        self.assertNotIn('sleep_for', text)
        text = source('rpcs3/Emu/RSX/RSXThread.cpp').split('std::string thread::pbd_freeze_state()', 1)[1].split('std::string thread::pbd_debug_state()', 1)[0]
        self.assertNotIn('read_graphics_outside(', text)
        self.assertIn('m_pbd_freeze_snapshot->take()', text)
        self.assertIn('owner did not publish', text)
        self.assertNotIn('host->push', text)
        self.assertNotIn('sleep_for', text)

    def test_join_wait_is_in_census(self):
        text = source('rpcs3/Emu/PBD/emulator/session/pbd_freeze_threads.h')
        self.assertTrue('joiner.load()' in text, 'joining PPU is missing its target object')

    def test_thread_record_fields(self):
        text = source('rpcs3/Emu/PBD/emulator/session/pbd_freeze_threads.h')
        self.assertIn('outside_thread_text(', text)
        text += source('rpcs3/Emu/PBD/core/session/pbd_freeze_external.h')
        for field in ('ppu_id', 'guest_pc', 'guest_lr', 'wait_kind', 'object_id', 'main_ppu_id', 'unavailable'):
            self.assertIn(field, text)
    def test_flip_summary_does_not_wait_for_a_lock(self):
        text = source('rpcs3/Emu/Cell/lv2/sys_rsx.cpp')
        body = text.split('std::string pbd_flip_debug_state()', 1)[1].split('// Unknown error', 1)[0]
        self.assertTrue('std::try_to_lock' in body, 'cold freeze writer can block on flip completion lock')

    def test_graphics_record_fields(self):
        text = source('rpcs3/Emu/PBD/core/session/pbd_freeze_external.h')
        for field in ('freeze_state', 'semaphore', 'fence', 'command_offset', 'flip_status'):
            self.assertIn(field, text)
if __name__ == '__main__':
    unittest.main()
