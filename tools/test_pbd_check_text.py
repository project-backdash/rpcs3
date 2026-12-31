import unittest

import pbd_check_text as checker


def twice(text):
    """`text` as it reads after Windows took its UTF-8 for text in the code page."""
    return "".join(bytes([b]).decode("cp1252") if b not in (0x81, 0x8d, 0x8f, 0x90, 0x9d) else chr(b) for b in text.encode("utf-8"))


class EncodedTwice(unittest.TestCase):
    def test_each_character_is_found_and_named(self):
        for meant in ("—", "’", "é", "Ð", "東", "\U0001f3ae"):
            with self.subTest(meant=ascii(meant)):
                self.assertEqual(checker.encoded_twice(f"a {twice(meant)} b"), [meant])

    def test_text_encoded_once_is_left_alone(self):
        for text in ("plain", "a — b", "“quoted”", "été", "東京", "3 × 4 °"):
            with self.subTest(text=ascii(text)):
                self.assertEqual(checker.encoded_twice(text), [])

    def test_added_double_plus_is_source_text(self):
        bad = twice("\u00e9")
        diff = f"+++ b/file.h\n@@ -0,0 +1,2 @@\n+++ {bad}\n+{bad}\n"
        self.assertEqual(checker.findings(diff), [("file.h", 1, "\u00e9"), ("file.h", 2, "\u00e9")])

    def test_only_added_lines_are_read_and_numbered(self):
        bad = twice("—")
        diff = f"--- a/one.h\n+++ b/one.h\n@@ -4,1 +7,2 @@ void f()\n-{bad}\n+fine\n+// {bad}\n--- /dev/null\n+++ b/two.md\n@@ -0,0 +1 @@\n+{bad}\n"
        self.assertEqual(checker.findings(diff), [("one.h", 8, "—"), ("two.md", 1, "—")])


if __name__ == "__main__":
    unittest.main()
