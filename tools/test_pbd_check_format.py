import subprocess
import unittest
from unittest.mock import patch

import pbd_check_format as checker


class FormatterFailure(unittest.TestCase):
    def test_a_longer_version_is_not_the_pinned_release(self):
        for version in ("120.1.8", "20.1.80", "20.1.8.1"):
            result = subprocess.CompletedProcess([], 0, f"clang-format version {version}\n", "")
            with self.subTest(version=version), patch.object(checker, "git", return_value="."), \
                    patch.object(checker, "run", return_value=result), patch.object(checker, "findings", return_value=[]):
                self.assertEqual(checker.main([]), 2)

    def inspect(self, code, stderr):
        with patch.object(checker, "run", return_value=subprocess.CompletedProcess([], code, "", stderr)):
            return checker.findings("clang-format", ".", ["test.cpp"])

    def test_formatting_violation_is_a_finding(self):
        self.assertEqual(self.inspect(1, "test.cpp:3:2: error: code should be clang-formatted [-Wclang-format-violations]"),
                         [("test.cpp", 3, 2)])

    def test_execution_error_is_not_clean(self):
        for stderr in ("clang-format: error: unknown argument --invalid", "invalid configuration", ""):
            with self.subTest(stderr=stderr), self.assertRaises(RuntimeError):
                self.inspect(1, stderr)

    def test_error_alongside_formatting_is_not_just_a_finding(self):
        with self.assertRaises(RuntimeError):
            self.inspect(1, "test.cpp:3:2: warning: code should be clang-formatted\nclang-format: error: bad configuration")


class ChangedLines(unittest.TestCase):
    def test_a_line_that_reads_as_upstreams_again_is_not_checked(self):
        diffs = {"rev": "@@ -3,2 +3,4 @@\n@@ -20 +22 @@\n@@ -30,2 +31,0 @@\n", checker.BASE: "@@ -4 +4,2 @@\n@@ -40,0 +41,3 @@\n"}
        checked = []

        def inspect(_program, _root, _paths, lines):
            checked.extend(lines)
            return [("test.cpp", 4, 1), ("test.cpp", 22, 1)]

        with patch.object(checker, "git", side_effect=lambda _root, *args: diffs[args[2]]), \
             patch.object(checker, "cpp_files", return_value=["test.cpp"]), patch.object(checker, "findings", side_effect=inspect):
            self.assertEqual(checker.check_changed("clang-format", ".", "rev"), (1, [("test.cpp", 4, 1)]))
        self.assertEqual(checked, ["--lines=4:5"])


if __name__ == "__main__":
    unittest.main()
