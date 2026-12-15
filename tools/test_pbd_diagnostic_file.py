"""Run only the portable diagnostic-file checks, without building the emulator."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]

class DiagnosticFile(unittest.TestCase):
    def test_production_writer(self):
        env = os.environ.copy()
        compiler = shutil.which("cl")
        if not compiler:
            roots = [Path("C:/Program Files/Microsoft Visual Studio"), Path("C:/Program Files (x86)/Microsoft Visual Studio")]
            scripts = [p for root in roots if root.exists() for p in root.glob("*/*/VC/Auxiliary/Build/vcvars64.bat")]
            self.assertTrue(scripts, "Visual Studio C++ tools are required for these headless checks")
            command = f'call "{scripts[0]}" >nul && set'
            setup = subprocess.run('cmd /d /s /c "' + command + '"', capture_output=True, text=True, check=True)
            for line in setup.stdout.splitlines():
                key, sep, value = line.partition("=")
                if sep and key: env[key] = value
            compiler = shutil.which("cl", path=env.get("Path", env.get("PATH")))
        self.assertIsNotNone(compiler)
        with tempfile.TemporaryDirectory(prefix="pbd-diagnostic-test-", dir=ROOT) as temp:
            binary = Path(temp) / "diagnostic-tests.exe"
            result = subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/W4", "/DPBD_DIAGNOSTIC_STANDALONE",
                                     f"/I{ROOT / 'rpcs3'}", str(ROOT / "rpcs3/tests/pbd/diagnostic_file_test.cpp"),
                                     str(ROOT / "rpcs3/Emu/PBD/platform/pbd_diagnostic_file.cpp"), str(ROOT / "rpcs3/Emu/PBD/platform/pbd_environment.cpp"),
                                     f"/Fe:{binary}"], cwd=temp, env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([str(binary)], cwd=temp, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            print(result.stdout.strip())
            shim = Path(temp) / "checks.h"
            shim.write_text(r'''#pragma once
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
namespace pbd::test {
template <class T> void check(const T& value, std::string_view what = "check failed", std::source_location at = std::source_location::current()) {
    if (!static_cast<bool>(value)) throw std::runtime_error(std::string(at.file_name()) + ":" + std::to_string(at.line()) + " " + std::string(what));
}
}
#define PBD_TEST(suite, name) void suite##_##name()
''')
            for name in ["peer_log_test.cpp", "correction_journal_test.cpp"]:
                text = (ROOT / "rpcs3/tests/pbd" / name).read_text(encoding="utf-8")
                text = text.replace('#include "pbd_test.h"', '#include "checks.h"')
                cases = re.findall(r"PBD_TEST\((\w+),\s*(\w+)\)", text)
                text += "\nint main() {\n" + "\n".join(f'{suite}_{case}();' for suite, case in cases)
                text += f'\nstd::cout << "{len(cases)} passed, 0 failed\\n";\n}}\n'
                source = Path(temp) / name
                source.write_text(text, encoding="utf-8")
                result = subprocess.run([compiler, "/nologo", "/std:c++20", "/EHsc", "/W4", "/utf-8", "/DNOMINMAX",
                                         f"/I{ROOT / 'rpcs3'}", str(source), str(ROOT / "rpcs3/Emu/PBD/platform/pbd_diagnostic_file.cpp"), str(ROOT / "rpcs3/Emu/PBD/platform/pbd_environment.cpp"), f"/Fe:{binary}"], cwd=temp, env=env, capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                result = subprocess.run([str(binary)], cwd=temp, capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                print(name + ": " + result.stdout.strip())

if __name__ == "__main__":
    unittest.main()
