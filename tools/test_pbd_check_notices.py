import unittest

import pbd_check_notices as checker

NOTICE = "Modified by Project Backdash, 2026-12-10 to 2026-12-28."


class ChangeNotices(unittest.TestCase):
    def test_a_missing_misplaced_doubled_or_impossible_notice_is_a_finding(self):
        self.assertEqual(checker.dates(f"// {NOTICE}\ncode\n"), (("2026-12-10", "2026-12-28"), None))
        self.assertEqual(checker.dates("// Modified by Project Backdash, 2026-12-10.\n"), (("2026-12-10", "2026-12-10"), None))
        for text in ("code\n", "\n" * checker.TOP + f"// {NOTICE}\n", f"// {NOTICE}\n// {NOTICE}\n",
                     "// Modified by Project Backdash, 2026-12-28 to 2026-12-10.\n", "// Modified by Project Backdash, 2026-02-30.\n",
                     "// Modified by Project Backdash.\n"):
            with self.subTest(text=text):
                self.assertTrue(checker.dates(text)[1])

    def test_a_new_notice_keeps_the_file_readable(self):
        for path, before, after in (
                ("a.cpp", '#include "stdafx.h"\n', f'// {NOTICE}\n#include "stdafx.h"\n'),
                ("a.h", "#pragma once\r\n", f"// {NOTICE}\r\n#pragma once\r\n"),
                ("CMakeLists.txt", "project(a)\n", f"# {NOTICE}\nproject(a)\n"),
                (".gitignore", "*.o\n", f"# {NOTICE}\n*.o\n"),
                ("a.md", "# Title\n", f"<!-- {NOTICE} -->\n# Title\n"),
                ("a.vcxproj", '\ufeff<?xml version="1.0"?>\r\n<Project/>\r\n',
                 f'\ufeff<?xml version="1.0"?>\r\n<!-- {NOTICE} -->\r\n<Project/>\r\n'),
                ("pre-commit.readme", "#!/bin/sh\nexit\n", f"#!/bin/sh\n# {NOTICE}\nexit\n"),
                ("a.json", '{\n  "version": 3,\n  "b": 1\n}\n',
                 f'{{\n  "version": 3,\n  "vendor": {{"backdash.gg/notice": "{NOTICE}"}},\n  "b": 1\n}}\n')):
            with self.subTest(path=path):
                self.assertEqual(checker.with_notice(before, path, "2026-12-10", "2026-12-28"), after)
                self.assertIsNone(checker.dates(after)[1])

    def test_a_later_change_moves_only_the_last_day(self):
        self.assertEqual(checker.with_notice(f"// {NOTICE}\ncode\n", "a.cpp", "2026-12-10", "2026-12-30"),
                         "// Modified by Project Backdash, 2026-12-10 to 2026-12-30.\ncode\n")

    def test_a_commit_that_only_dates_the_file_is_no_change(self):
        log = (f"@2026-12-30\n--- a/a.cpp\n+++ b/a.cpp\n@@ -0,0 +1 @@\n+// {NOTICE}\n"
               "@2026-12-28\n--- a/a.cpp\n+++ b/a.cpp\n@@ -4 +4 @@\n-old\n+new\n"
               "@2026-12-10\nBinary files a/a.ico and b/a.ico differ\n")
        self.assertEqual(checker.change_days(log), ["2026-12-28", "2026-12-10"])
        self.assertEqual(checker.without_notice(f"// {NOTICE}\ncode\n"), checker.without_notice("code\n"))


if __name__ == "__main__":
    unittest.main()
