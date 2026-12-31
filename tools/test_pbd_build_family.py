"""Exercise build-time identity with real Git trees and both output locations."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest


class PlayerRecipes(unittest.TestCase):
    root = Path(__file__).resolve().parents[1]

    def test_native_fonts_follow_the_executable(self):
        rules = (self.root / "rpcs3/CMakeLists.txt").read_text(encoding="utf-8")
        start = rules.index("add_custom_target(pbd_native_fonts")
        stop = rules.index("add_dependencies(rpcs3 pbd_native_fonts)", start)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fonts = root / "Emu/RSX/Overlays/PbdFonts"
            fonts.mkdir(parents=True)
            (fonts / "face.ttf").write_bytes(b"font")
            (root / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.20)\nproject(Fonts NONE)\n'
                'add_executable(rpcs3 IMPORTED)\n'
                'set_target_properties(rpcs3 PROPERTIES IMPORTED_LOCATION_MINSIZEREL '
                '"${CMAKE_BINARY_DIR}/rpcs3/rpcs3")\n' + rules[start:stop])
            subprocess.run(["cmake", "-G", "Ninja", "-B", "out", "-DCMAKE_BUILD_TYPE=MinSizeRel"],
                           cwd=root, check=True, capture_output=True)
            subprocess.run(["cmake", "--build", "out", "--target", "pbd_native_fonts"],
                           cwd=root, check=True, capture_output=True)
            self.assertEqual((root / "out/rpcs3/fonts/face.ttf").read_bytes(), b"font")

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
    def test_qt_deployment_from_a_path_with_spaces(self):
        with tempfile.TemporaryDirectory(prefix="qt fixture ") as directory:
            root = Path(directory)
            deploy = root / "bin/windeployqt.cmd"
            deploy.parent.mkdir()
            deploy.write_text("@echo ran>invoked\n@exit /b 17\n")
            for project in ("rpcs3/rpcs3.vcxproj", "rpcs3/tests/rpcs3_test.vcxproj"):
                rules = (self.root / project).read_text(encoding="utf-8")
                commands = re.findall(r"<PostBuildEvent[^>]*>\s*<Command>(.*?)</Command>", rules, re.S)
                self.assertEqual(len(commands), 2)
                for command in commands:
                    # Run the checked deployment command with a failing tool in place of the Qt binary.
                    self.assertIn(r"$(QTDIR)\bin\windeployqt.exe", command)
                    command = command.replace("$(QTDIR)", directory).replace("windeployqt.exe", "windeployqt.cmd")
                    command = command.replace("$(TargetDir)", directory + "\\").replace("$(TargetPath)", "test.exe")
                    command = command.replace("$(ProjectDir)", directory + "\\")
                    script = root / "deploy.cmd"
                    script.write_text("call " + command.strip() + "\nexit /b 0\n")
                    result = subprocess.run(["cmd.exe", "/d", "/c", "call", script], cwd=root, capture_output=True)
                    self.assertEqual(result.returncode, 17, result.stderr)
                    self.assertTrue((root / "invoked").is_file())
                    (root / "invoked").unlink()
                    self.assertFalse((root / "fonts").exists())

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


@unittest.skipUnless(os.name == "nt", "Windows build script")
class WindowsBuildScript(unittest.TestCase):
    """Runs the real script in a repository without dependencies, where it stops at the first missing one."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="pbd-")
        self.addCleanup(temporary.cleanup)
        # The longest folder the script accepts.
        parent = str(Path(temporary.name).resolve())
        self.root = Path(parent, "x" * (80 - len(parent) - 1))
        scripts = Path(__file__).with_name("pbd")
        shutil.copytree(scripts, self.root / "tools/pbd")
        (self.root / "rpcs3.sln").touch()
        self.definition = self.root / "3rdparty/library.txt"
        self.definition.parent.mkdir()
        self.definition.write_text("pinned\n")
        self.git("init", "--quiet")
        self.commit()
        lock = json.loads((scripts / "dependencies.lock.json").read_text(encoding="utf-8"))
        lock.update(rpcs3_commit=self.git("rev-parse", "HEAD"), thirdparty_tree=self.git("rev-parse", "HEAD:3rdparty"))
        (self.root / "tools/pbd/dependencies.lock.json").write_text(json.dumps(lock))
        self.commit()

    def git(self, *args):
        return subprocess.check_output(["git", "-C", str(self.root), *args], text=True).strip()

    def commit(self):
        self.git("add", ".")
        self.git("-c", "user.name=Fixture", "-c", "user.email=fixture@localhost", "commit", "--quiet", "-m", "Record")

    def check(self, *options):
        shell = shutil.which("powershell") or shutil.which("pwsh")
        result = subprocess.run([shell, "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File",
                                 str(self.root / "tools/pbd/build-rpcs3.ps1"), "-CheckOnly", *options],
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        return " ".join((result.stdout + result.stderr).split())

    def test_a_path_too_long_for_the_linker_stops_before_the_dependencies(self):
        self.assertIn("Missing Qt dependency", self.check())
        self.root = self.root.rename(str(self.root) + "x")
        refusal = self.check()
        self.assertNotIn("Missing Qt dependency", refusal)
        self.assertIn(r"C:\src\pbd", refusal)

    def test_only_a_release_refuses_edited_dependencies(self):
        for options in ([], ["-ReleaseBuild"]):
            self.assertIn("Missing Qt dependency", self.check(*options))
        self.definition.write_text("edited\n")
        self.assertIn("Missing Qt dependency", self.check())
        self.assertNotIn("Missing Qt dependency", self.check("-ReleaseBuild"))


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
        self.source = self.root / "source.cpp"
        self.source.write_text("committed\n")
        self.git("init", "--quiet")
        self.commit()

    def git(self, *args, root=None):
        return subprocess.check_output(["git", "-C", str(root or self.root), *args], text=True).strip()

    def commit(self, root=None):
        self.git("add", ".", root=root)
        self.git("-c", "user.name=Fixture", "-c", "user.email=fixture@localhost",
                 "commit", "--quiet", "-m", "Record source", root=root)

    def generate(self, filename, *options):
        output = self.root.parent / (self.root.name + filename)
        self.addCleanup(output.unlink, missing_ok=True)
        result = subprocess.run(["cmake", f"-DSOURCE_ROOT={self.root}", f"-DOUTPUT_HEADER={output}", *options,
                                 "-P", str(Path(__file__).with_name("pbd_build_family.cmake"))],
                                text=True, capture_output=True)
        return result, output

    def family(self, *options):
        """The family and source id an executable built now would carry, as the launcher reads them."""
        result, output = self.generate("-family.h", *options)
        self.assertEqual(result.returncode, 0, result.stderr)
        marker = re.search(r'"PBD_NATIVE_FAMILY_V1_([0-9a-f]{64})_([0-9a-f]{40})"', output.read_text())
        self.assertIsNotNone(marker, output.read_text())
        return marker.groups()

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

    def test_ambiguous_untracked_names_cannot_hide_local_changes(self):
        for name in (["a;b.cpp"] if os.name == "nt" else ["a;b.cpp", "a\nb.cpp"]):
            with self.subTest(name=name):
                path = self.root / name
                path.write_text("local")
                result, _ = self.generate("-ambiguous.h")
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("Ambiguous untracked native path", result.stderr)
                path.unlink()

    def test_every_local_change_gets_a_family_of_its_own(self):
        seen = [self.family()]

        def check_new_family():
            changed = self.family()
            for family, source in seen:
                self.assertNotEqual(changed[0], family)
                self.assertNotEqual(changed[1], source)
            self.assertEqual(changed, self.family(), "an unchanged tree keeps its family between builds")
            seen.append(changed)

        self.source.write_text("first edit\n")
        check_new_family()
        self.source.write_text("second edit\n")
        check_new_family()
        self.git("add", ".")
        self.assertEqual(self.family(), seen[-1], "staging an edit does not change what is built")
        added = self.root / "näme with space.cpp"
        added.write_text("first\n")
        check_new_family()
        added.write_text("other\n")
        check_new_family()
        added.unlink()
        self.git("reset", "--quiet", "--hard")
        self.assertEqual(self.family(), seen[0])

    def test_edits_inside_a_submodule_count(self):
        temporary = tempfile.TemporaryDirectory(prefix="pbd-native-library-")
        self.addCleanup(temporary.cleanup)
        library = Path(temporary.name)
        (library / "library.c").write_text("committed\n")
        self.git("init", "--quiet", root=library)
        self.commit(library)
        self.git("-c", "protocol.file.allow=always", "submodule", "--quiet", "add", str(library), "3rdparty/library")
        self.git("config", "-f", ".gitmodules", "submodule.3rdparty/library.ignore", "dirty")
        self.commit()
        module = self.root / "3rdparty/library"
        committed = self.family("-DRELEASE_BUILD=ON")
        (module / "library.o").write_text("build output\n")
        self.assertEqual(self.family("-DRELEASE_BUILD=ON"), committed)
        (module / "library.c").write_text("first edit\n")
        first = self.family()
        (module / "library.c").write_text("second edit\n")
        self.assertEqual(len({committed, first, self.family()}), 3)
        refused, _ = self.generate("-release.h", "-DRELEASE_BUILD=ON")
        self.assertNotEqual(refused.returncode, 0)

        if os.name == "nt":
            script = Path(__file__).with_name("pbd") / "build-rpcs3.ps1"
            command = next(line for line in script.read_text(encoding="utf-8").splitlines()
                           if line.strip().startswith("& git ") and "--output=$sourcePatch" in line)
            patch = library / "source.patch"
            shell = shutil.which("powershell") or shutil.which("pwsh")
            subprocess.run([shell, "-NoProfile", "-NonInteractive", "-Command",
                            "$source = $env:FIXTURE; $sourcePatch = $env:PATCH; " + command + "; exit $LASTEXITCODE"],
                           env=dict(os.environ, FIXTURE=str(self.root), PATCH=str(patch)), check=True)
            (module / "library.c").write_text("committed\n")
            self.git("apply", str(patch))
            self.assertEqual((module / "library.c").read_text(), "second edit\n")

    def test_another_repository_inside_the_tree_does_not_stop_a_build(self):
        committed = self.family()
        nested = self.root / "nested"
        self.git("init", "--quiet", "nested")
        (nested / "file.txt").write_text("nested\n")
        self.commit(nested)
        self.assertNotEqual(self.family(), committed)

    def test_a_release_refuses_local_changes(self):
        self.assertEqual(self.family("-DRELEASE_BUILD=ON"), self.family())
        for path in (self.source, self.root / "untracked.cpp"):
            path.write_text("local\n")
            result, output = self.generate("-release.h", "-DRELEASE_BUILD=ON")
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(output.exists())
            self.git("reset", "--quiet", "--hard")

    @unittest.skipUnless(shutil.which("ninja"), "Ninja is required to check its incremental dependency graph")
    def test_incremental_link_uses_current_family_in_one_build(self):
        rules = Path(__file__).resolve().parents[1] / "rpcs3/pbd-build-family.cmake"
        (self.root / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.20)\nproject(BuildIdentity CXX)\nadd_executable(rpcs3 main.cpp)\n'
            f'include("{rules.as_posix()}")\n')
        (self.root / ".gitignore").write_text("/pbd-build-family.h\n/build/\n")
        (self.root / "main.cpp").write_text('#include "pbd-build-family.h"\n#include <stdio.h>\n'
                                            'int main() { puts(PBD_NATIVE_BUILD_MARKER); }\n')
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
        local = build_marker()
        self.commit()
        second = self.git("rev-parse", "HEAD^{tree}")
        self.assertNotEqual(first, second)
        self.assertFalse(local.endswith((first, second)), f"Local changes carry a committed tree: {local}")
        marker = build_marker()
        self.assertTrue(marker.endswith(second), f"Incremental link still contains {marker}")


if __name__ == "__main__":
    unittest.main()
