"""Check the native test inputs without configuring the emulator or its dependencies."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[1]
TESTS = ROOT / "rpcs3/tests/pbd"
NS = "{http://schemas.microsoft.com/developer/msbuild/2003}"


class NativeProjects(unittest.TestCase):
    def test_capture_preparation_unwinds_on_both_hosts(self):
        # Making the memory block can throw after vkCreateBuffer succeeds. A delegating
        # constructor only runs the buffer destructor on that path with unwinding enabled.
        cmake = (ROOT / "rpcs3/Emu/CMakeLists.txt").read_text(encoding="utf-8")
        consumers = cmake.split("set(RPCS3_EXCEPTION_CONSUMERS", 1)[1].split(")", 1)[0]
        project = ET.parse(ROOT / "rpcs3/VKGSRender.vcxproj")
        flags = {item.get("Include", "").replace("\\", "/"): item.findtext(NS + "ExceptionHandling")
                 for item in project.iter(NS + "ClCompile")}
        for file in ("vkutils/buffer_object.cpp", "vkutils/memory.cpp", "VKResourceManager.cpp",
                     "VKFramebuffer.cpp", "VKRenderPass.cpp"):
            self.assertIn(f'"RSX/VK/{file}"', consumers)
            self.assertEqual(flags[f"Emu/RSX/VK/{file}"], "Sync", file)
        source = (ROOT / "rpcs3/Emu/RSX/VK/vkutils/buffer_object.cpp").read_text(encoding="utf-8")
        constructors = source.split("buffer::buffer(")[1:]
        self.assertEqual(len(constructors), 2)
        for constructor in constructors:
            self.assertIn(": buffer(dev)", constructor.split("{", 1)[0])

    def test_refused_attachments_do_not_expose_driver_output(self):
        # A failed create can write an unusable handle. Optional errors can return to the caller.
        vk = ROOT / "rpcs3/Emu/RSX/VK/vkutils"
        for file, create in (("image.cpp", "vkCreateImageView"), ("framebuffer_object.hpp", "vkCreateFramebuffer")):
            source = (vk / file).read_text(encoding="utf-8")
            output = source.split(create + "(", 1)[1].split(")", 1)[0]
            self.assertNotIn("&value", output)

    def test_mapping_failure_returns_no_pointer_even_during_device_recovery(self):
        memory = (ROOT / "rpcs3/Emu/RSX/VK/vkutils/memory.cpp").read_text(encoding="utf-8")
        for allocator in ("mem_allocator_vk", "mem_allocator_vma"):
            mapping = memory.split(f"void* {allocator}::map(", 1)[1].split(f"void {allocator}::unmap(", 1)[0]
            failed = mapping.split("if (result != VK_SUCCESS)", 1)[-1].split("}", 1)[0]
            self.assertIn("result == VK_ERROR_DEVICE_LOST", failed)
            self.assertRegex(failed, r"die_with_error\(result\);\s+return nullptr;")

    def test_picture_storage_cannot_evict_renderer_resources(self):
        vk = ROOT / "rpcs3/Emu/RSX/VK"
        present = (vk / "VKPresent.cpp").read_text(encoding="utf-8")
        capture = present.split("const auto capture_media =", 1)[1].split("if (image_to_flip && need_media_capture)", 1)[0]
        prepare, record = capture.split("if (!pbd::clips::submit_readback(prepare))", 1)
        self.assertIn("shot.prepare(", prepare)
        self.assertIn("VK_IMAGE_CREATE_IGNORE_VMEM_PRESSURE_RPCS3", prepare)
        self.assertIn("shot.pixels.copy_area(", record)
        staging = (vk / "pbd_frame_readback.cpp").read_text(encoding="utf-8")
        self.assertIn("VK_BUFFER_CREATE_IGNORE_VMEM_PRESSURE_RPCS3", staging)

    def test_offscreen_overlay_pass_follows_its_attachment(self):
        # Screen and recording formats can differ. Check the real binding sites without a GPU.
        vk = ROOT / "rpcs3/Emu/RSX/VK"
        present = (vk / "VKPresent.cpp").read_text(encoding="utf-8")
        draw, capture = present.split("const auto capture_media =", 1)
        capture, screen = capture.split("if (image_to_flip && need_media_capture)", 1)
        self.assertNotIn("get_surface_format()", capture)
        self.assertIn("get_renderpass_key(m_overlay_recording_img->format())", capture)
        self.assertIn("get_renderpass_key(m_swapchain->get_surface_format())", screen)
        self.assertIn("fbo->info.renderPass", draw.split("const auto render_overlays =", 1)[1])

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
include("${TEST_DIR}/../../../core/tests.cmake")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/core.txt" "${PBD_CORE_TESTS}")
""", encoding="utf-8")
            subprocess.run(
                ["cmake", f"-DTEST_DIR={TESTS.as_posix()}", f"-DTEST_SYSTEM={system}", "-P", script],
                cwd=directory, check=True,
            )
            sources = (Path(directory) / "sources.txt").read_text(encoding="utf-8").split(";")
            core = (Path(directory) / "core.txt").read_text(encoding="utf-8").split(";")
        return [Path(path) for path in sources], [TESTS / name for name in core]

    def test_every_native_test_source_builds_on_at_least_one_host(self):
        windows, core = self.cmake_sources("Windows")
        linux, _ = self.cmake_sources("Linux")
        self.assertCountEqual(core, set(core))
        self.assertLessEqual(set(core), set(windows) | set(linux))
        self.assertEqual(set(windows) | set(linux), set(TESTS.glob("*.cpp")))
        self.assertCountEqual(linux, set(linux))
        self.assertIn(TESTS / "linux_game_host_test.cpp", linux)
        self.assertNotIn(TESTS / "linux_game_host_test.cpp", windows)
        self.assertIn(TESTS / "clip_frames_test.cpp", windows)
        self.assertNotIn(TESTS / "clip_frames_test.cpp", linux)

    def test_windows_test_sources_match_cmake(self):
        expected, _ = self.cmake_sources("Windows")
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

    def test_visual_studio_shows_the_sources_in_their_own_folders(self):
        for name in ("emucore", "rpcs3"):
            project = ET.parse(ROOT / f"rpcs3/{name}.vcxproj")
            filters = ET.parse(ROOT / f"rpcs3/{name}.vcxproj.filters")
            folders = {item.attrib["Include"] for item in filters.iter(NS + "Filter") if "Include" in item.attrib}
            for kind in ("ClCompile", "ClInclude"):
                def ours(tree):
                    items = (item for item in tree.iter(NS + kind) if "Include" in item.attrib)
                    return {item.attrib["Include"]: item.findtext(NS + "Filter") for item in items
                            if item.attrib["Include"].startswith("Emu\\PBD\\")}
                expected = {path: path.rpartition("\\")[0] for path in ours(project)}
                self.assertEqual(ours(filters), expected, name)
                self.assertLessEqual(set(expected.values()), folders, name)

    def test_windows_diagnostic_filter_names_native_cases(self):
        workflow = (ROOT / ".github/workflows/pbd-checks.yml").read_text(encoding="utf-8")
        windows = workflow.split("\n  windows:", 1)[1].split("\n  native:", 1)[0]
        diagnostic = windows.split("/p:PbdDiagnosticBuild=true", 1)[1]
        self.assertIn("rpcs3_test.exe \"--gtest_filter=$($required", diagnostic)
        required = set(re.findall(r"'(Pbd\w+\.\w+)'", diagnostic))
        self.assertIn("PbdHookConfigurationDeathTest.MalformedSettingsUseControlledLaunchRefusal", required)
        self.assertIn("PbdSessionMeasurementDeathTest.ScopesNeedNoHeapAndWrongCountersStopSampling", required)
        sources, _ = self.cmake_sources("Windows")
        cases = {f"{suite}.{name}" for source in sources
                 for suite, name in re.findall(r"PBD_TEST\((\w+),\s*(\w+)\)", source.read_text(encoding="utf-8"))}
        self.assertFalse(required - cases, required - cases)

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
