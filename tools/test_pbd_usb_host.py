"""Structural USB guards; emulated transfer completion still needs a boot check."""
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]


def body(source, marker):
    start = source.index("{", source.index(marker))
    depth = 1
    for index in range(start + 1, len(source)):
        depth += (source[index] == "{") - (source[index] == "}")
        if not depth:
            return source[start + 1:index]
    raise AssertionError(f"unclosed body: {marker}")


class HostUsbBootTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = (ROOT / "rpcs3/Emu/Cell/lv2/sys_usbd.cpp").read_text(encoding="utf-8")
        cls.constructor = body(cls.source, "usb_handler_thread::usb_handler_thread()")

    def test_host_passthrough_defaults_off(self):
        config = (ROOT / "rpcs3/Emu/system_config.h").read_text(encoding="utf-8")
        self.assertTrue(re.search(r'cfg::_bool\s+usb_passthrough\s*\{\s*this,\s*"Host USB passthrough",\s*false\s*\}', config),
                        "host USB passthrough must default to false")

    def test_initialization_and_hotplug_require_explicit_passthrough(self):
        self.assertTrue("if (g_cfg.io.usb_passthrough)" in self.constructor,
                        "host initialization must require passthrough")
        guarded = body(self.constructor, "if (g_cfg.io.usb_passthrough)")
        for call in ("libusb_init_context(", "libusb_init(", "libusb_hotplug_register_callback("):
            with self.subTest(call=call):
                self.assertEqual(self.constructor.count(call), 1)
                self.assertEqual(guarded.count(call), 1)
        self.assertIn("libusb_context* ctx = nullptr;", self.source)

    def test_initial_scan_requires_a_context_without_skipping_emulated_devices(self):
        self.assertTrue(re.search(r"if\s*\(ctx\)\s*(?:\{\s*)?perform_scan\(\);", self.constructor),
                        "the initial scan must never receive a null context")
        self.assertEqual(self.constructor.count("perform_scan();"), 1)
        self.assertIn("if (g_cfg.io.usb_passthrough)", self.constructor)
        guarded = body(self.constructor, "if (g_cfg.io.usb_passthrough)")
        # These run with or without passthrough, so host devices cannot suppress their emulated replacements.
        for operation in ("g_cfg_usio.load()", "entry.make_instance(i, get_new_location())",
                          "std::make_shared<usb_device_vfs>", "std::make_shared<usb_device_mic>"):
            with self.subTest(operation=operation):
                self.assertIn(operation, self.constructor)
                self.assertNotIn(operation, guarded)
        self.assertRegex(body(self.source, "usb_handler_thread::~usb_handler_thread()"),
                         r"if\s*\(ctx\)\s*libusb_exit\(ctx\);")

    def test_handler_context_guards_cover_only_host_operations(self):
        handler = body(self.source, "void usb_handler_thread::operator()()")
        # These source checks cannot prove that a guest receives transfer completion.
        # The handler must also be checked with an emulated device during boot.
        self.assertRegex(handler, r"while\s*\(thread_ctrl::state\(\)\s*!=\s*thread_state::aborting\)",
                         "emulated transfers need the loop even without a host context")
        self.assertRegex(handler, r"if\s*\(ctx\s*&&\s*now\s*>\s*usb_hotplug_timeout\)",
                         "periodic host scanning needs a context")
        self.assertRegex(handler, r"if\s*\(ctx\)\s*(?:\{\s*)?libusb_handle_events_timeout_completed\(",
                         "host event handling needs a context")


if __name__ == "__main__":
    unittest.main()
