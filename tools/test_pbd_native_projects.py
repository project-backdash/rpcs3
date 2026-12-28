"""Check the native test inputs without configuring the emulator or its dependencies."""
from pathlib import Path
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[1]
TESTS = ROOT / "rpcs3/tests/pbd"
NS = "{http://schemas.microsoft.com/developer/msbuild/2003}"


class NativeProjects(unittest.TestCase):
    @staticmethod
    def cmake_sources(system):
        # Evaluate the list and its platform conditions without creating a target.
        with tempfile.TemporaryDirectory() as directory:
            script = Path(directory) / "sources.cmake"
            script.write_text("""
set(CMAKE_SYSTEM_NAME "${TEST_SYSTEM}")
if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    set(WIN32 TRUE)
else()
    set(WIN32 FALSE)
endif()
function(target_sources target visibility)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/sources.txt" "${ARGN}")
endfunction()
function(set_source_files_properties)
endfunction()
include("${TEST_DIR}/pbd_tests.cmake")
""", encoding="utf-8")
            subprocess.run(
                ["cmake", f"-DTEST_DIR={TESTS.as_posix()}", f"-DTEST_SYSTEM={system}", "-P", script],
                cwd=directory, check=True,
            )
            sources = (Path(directory) / "sources.txt").read_text(encoding="utf-8").split(";")
        return [Path(path) for path in sources]

    def test_every_native_test_source_builds_on_at_least_one_host(self):
        windows = self.cmake_sources("Windows")
        linux = self.cmake_sources("Linux")
        self.assertEqual(set(windows) | set(linux), set(TESTS.glob("*.cpp")))
        self.assertCountEqual(linux, set(linux))
        self.assertIn(TESTS / "linux_game_host_test.cpp", linux)
        self.assertNotIn(TESTS / "linux_game_host_test.cpp", windows)
        self.assertIn(TESTS / "clip_frames_test.cpp", windows)
        self.assertNotIn(TESTS / "clip_frames_test.cpp", linux)

    def test_windows_test_sources_match_cmake(self):
        expected = self.cmake_sources("Windows")
        self.assertIn(TESTS / "install_argument_test.cpp", expected)
        self.assertIn(TESTS / "package_path_test.cpp", expected)
        props = ET.parse(TESTS / "pbd_tests.props")
        actual = []
        for item in props.iter(NS + "ClCompile"):
            path = TESTS / item.attrib["Include"].removeprefix("$(MSBuildThisFileDirectory)")
            self.assertTrue(path.is_file(), path)
            self.assertEqual(item.findtext(NS + "ExceptionHandling"), "Sync", path)
            actual.append(path)
        self.assertCountEqual(actual, expected)

    def test_windows_copies_the_notice_files_to_the_test_output(self):
        props = ET.parse(TESTS / "pbd_tests.props")
        notices = {path.name for path in (TESTS / "fixtures/notices").glob("*.pbd")}
        self.assertTrue(notices)
        items = props.findall(f"./{NS}ItemGroup/{NS}PbdNotice")
        self.assertCountEqual([item.attrib["Include"] for item in items],
                              ["$(MSBuildThisFileDirectory)fixtures\\notices\\" + name for name in notices])
        target = props.find(f"./{NS}Target[@AfterTargets='Build']/{NS}Copy[@SourceFiles='@(PbdNotice)']")
        self.assertIsNotNone(target)
        self.assertEqual(target.attrib["DestinationFolder"], r"$(TargetDir)rpcs3\tests\pbd\fixtures\notices")
