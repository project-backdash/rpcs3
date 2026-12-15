"""Exercise build-time identity with real Git trees and both output locations."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import textwrap
import unittest


class PlayerRecipes(unittest.TestCase):
    root = Path(__file__).resolve().parents[1]

    def test_linux_preset_resets_a_diagnostic_cache(self):
        rules = (self.root / "CMakeLists.txt").read_text(encoding="utf-8")
        start = rules.index("option(PBD_DIAGNOSTIC_BUILD ")
        stop = rules.index("option(BUILD_RPCS3_TESTS ", start)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            shutil.copyfile(self.root / "CMakePresets.json", root / "CMakePresets.json")
            (root / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.20)\nproject(Flags NONE)\n'
                + rules[start:stop]
                + 'get_directory_property(definitions COMPILE_DEFINITIONS)\n'
                'file(WRITE "${CMAKE_BINARY_DIR}/flag" "${PBD_DIAGNOSTIC_BUILD}:${definitions}")\n')
            for flags, expected in [([], "OFF:"), (["-DPBD_DIAGNOSTIC_BUILD=ON"],
                                    "ON:PBD_DIAGNOSTIC_BUILD=1"), ([], "OFF:")]:
                subprocess.run(["cmake", "--preset", "pbd-linux", *flags], cwd=root,
                               check=True, capture_output=True)
                self.assertEqual((root / "build/linux/flag").read_text(), expected)

    @unittest.skipUnless(os.name == "nt", "Visual Studio property sheet")
    def test_windows_diagnostic_definition_requires_opt_in(self):
        msbuild = shutil.which("msbuild")
        self.assertIsNotNone(msbuild, "Use a Visual Studio developer prompt")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            props = self.root / "buildfiles/msvc/rpcs3_default.props"
            project = root / "options.proj"
            project.write_text(
                '<Project>\n'
                '  <Import Project="$(Defaults)" />\n'
                '  <ItemGroup><ClCompile Include="probe.cpp" /></ItemGroup>\n'
                '  <Target Name="Inspect">\n'
                '    <WriteLinesToFile File="flags.txt" Overwrite="true" '
                'Lines="%(ClCompile.PreprocessorDefinitions)" />\n'
                '  </Target>\n'
                '</Project>\n', encoding="utf-8")
            env = {k: v for k, v in os.environ.items() if k.upper() != "PBDDIAGNOSTICBUILD"}
            for value in (None, "true", "false"):
                flags = [f"/p:PbdDiagnosticBuild={value}"] if value else []
                subprocess.run([msbuild, project, "/nologo", "/nr:false", "/t:Inspect",
                                f"/p:Defaults={props}", *flags], cwd=root, env=env, check=True)
                definitions = (root / "flags.txt").read_text(encoding="utf-8-sig").splitlines()
                self.assertIn("NOMINMAX", definitions)
                self.assertEqual([d for d in definitions if d.split("=")[0] == "PBD_DIAGNOSTIC_BUILD"],
                                 ["PBD_DIAGNOSTIC_BUILD=1"] if value == "true" else [])

    def test_windows_release_sets_the_diagnostic_property_explicitly(self):
        script = (self.root / "tools/pbd/build-rpcs3.ps1").read_text(encoding="utf-8")
        arguments = script.split("$arguments = @(", 1)[1].split("\n    )", 1)[0]
        self.assertIn("'/p:PbdDiagnosticBuild=false'", arguments)

    def test_windows_root_check_precedes_dependencies_in_the_source(self):
        script = (self.root / "tools/pbd/build-rpcs3.ps1").read_text(encoding="utf-8")
        self.assertIn("if ($repository.Length -gt 80)", script)
        self.assertLess(script.index("$repository.Length"), script.index("storage-guard.ps1"))

    @unittest.skipUnless(os.name == "nt", "Windows build script")
    def test_windows_linker_limit_accepts_80_and_refuses_81(self):
        shell = shutil.which("powershell") or shutil.which("pwsh")
        script = (self.root / "tools/pbd/build-rpcs3.ps1").read_text(encoding="utf-8")
        guard = script[script.index("$source = $repository"):script.index("$executable = Join-Path")]
        for size, expected in ((80, 0), (81, 1)):
            command = f"$repository = 'x' * {size}\n" + guard + "Write-Output 'Reached dependency checks'"
            result = subprocess.run([shell, "-NoProfile", "-NonInteractive", "-Command", command],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, expected)
            self.assertEqual("Reached dependency checks" in result.stdout, expected == 0)
            if expected:
                self.assertEqual(len(result.stderr.strip().splitlines()), 1)
                self.assertIn(r"C:\src\pbd", result.stderr)


class BuildFamilyTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="pbd-native-family-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        (self.root / "tools").mkdir()
        self.peer = self.root / "rpcs3/Emu/PBD/core/peer/pbd_peer_message.h"
        self.peer.parent.mkdir(parents=True)
        self.peer.write_text("input_version = 12;\ncustom_input_version = 13;\n")
        self.config = self.root / "tools/pbd_build_family.json"
        self.config.write_text(json.dumps({"sessionRules": 1, "replayFormat": "pbd-replay-v2:2:draft-2"}))
        self.git("init", "--quiet")
        self.commit()

    def git(self, *args):
        return subprocess.check_output(["git", "-C", str(self.root), *args], text=True).strip()

    def commit(self):
        self.git("add", ".")
        self.git("-c", "user.name=Fixture", "-c", "user.email=fixture@localhost",
                 "commit", "--quiet", "-m", "Record source")

    def generate(self, filename):
        output = self.root.parent / (self.root.name + filename)
        self.addCleanup(output.unlink, missing_ok=True)
        result = subprocess.run(["cmake", f"-DSOURCE_ROOT={self.root}", f"-DOUTPUT_HEADER={output}",
                                 "-P", str(Path(__file__).with_name("pbd_build_family.cmake"))],
                                text=True, capture_output=True)
        return result, output

    def test_identical_tree_has_identical_windows_and_linux_marker(self):
        windows, win = self.generate("-windows.h")
        linux, elf = self.generate("-linux.h")
        self.assertEqual(windows.returncode, 0, windows.stderr)
        self.assertEqual(linux.returncode, 0, linux.stderr)
        self.assertEqual(win.read_bytes(), elf.read_bytes())
        tree = self.git("rev-parse", "HEAD^{tree}")
        expected = hashlib.sha256(f"pbd-native-family-v1\n{tree}\n1\n12,13\npbd-replay-v2:2:draft-2\n".encode()).hexdigest()
        self.assertIn(f"PBD_NATIVE_FAMILY_V1_{expected}_{tree}", win.read_text())

    def test_changed_source_updates_existing_header(self):
        before, output = self.generate("-update.h")
        self.assertEqual(before.returncode, 0, before.stderr)
        original = output.read_text()
        self.peer.write_text("input_version = 14;\ncustom_input_version = 15;\n")
        self.commit()
        after, output = self.generate("-update.h")
        self.assertEqual(after.returncode, 0, after.stderr)
        self.assertNotEqual(original, output.read_text())
        self.assertIn(self.git("rev-parse", "HEAD^{tree}"), output.read_text())

    def test_uncommitted_source_cannot_reuse_committed_tree_identity(self):
        self.peer.write_text("input_version = 14;\ncustom_input_version = 15;\n")
        result, output = self.generate("-dirty.h")
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(output.exists())

    @unittest.skipUnless(shutil.which("ninja"), "Ninja is required to check its incremental dependency graph")
    def test_incremental_link_uses_current_family_in_one_build(self):
        native = Path(__file__).resolve().parents[1]
        rules = (native / "rpcs3/CMakeLists.txt").read_text()
        start = rules.index("    # Build rpcs3 executable\n")
        end = rules.index('    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")', start)
        (self.root / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.20)\nproject(BuildIdentity C)\n'
            + textwrap.dedent(rules[start:end]).replace("main.cpp", "main.c").replace(" WIN32 MACOSX_BUNDLE", "")
            + 'target_sources(rpcs3 PRIVATE main.c)\n')
        (self.root / ".gitignore").write_text("/pbd-build-family.h\n/build/\n")
        (self.root / "main.c").write_text('#include "pbd-build-family.h"\n#include <stdio.h>\n'
                                            'int main(void) { puts(PBD_NATIVE_BUILD_MARKER); }\n')
        shutil.copyfile(native / "tools/pbd_build_family.cmake", self.root / "tools/pbd_build_family.cmake")
        self.commit()
        first = self.git("rev-parse", "HEAD^{tree}")
        build = self.root / "build"
        subprocess.run(["cmake", "-G", "Ninja", "-S", str(self.root), "-B", str(build)],
                       check=True, capture_output=True)
        executable = build / ("rpcs3.exe" if os.name == "nt" else "rpcs3")

        def build_marker():
            subprocess.run(["cmake", "--build", str(build)], check=True, capture_output=True)
            return subprocess.check_output([str(executable)], text=True).strip()

        self.assertTrue(build_marker().endswith(first))
        self.config.write_text(json.dumps({"sessionRules": 2, "replayFormat": "pbd-replay-v2:2:draft-2"}))
        self.commit()
        second = self.git("rev-parse", "HEAD^{tree}")
        self.assertNotEqual(first, second)
        marker = build_marker()
        self.assertTrue(marker.endswith(second), f"Incremental link still contains {marker}")


if __name__ == "__main__":
    unittest.main()
