import hashlib
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import unittest

import pbd_check_assets as checker


class Assets(unittest.TestCase):
    def test_stage_names_match_launcher(self):
        # Update this snapshot and its LF digest together from product/launcher/game-data.
        data = (checker.ROOT / "tools/testdata/stage-names-v1.json").read_text(encoding="utf-8")
        self.assertEqual(hashlib.sha256(data.encode()).hexdigest(),
                         "a08c9ec198e285bd3e12eeedc285b0dfe90ddb134e894c3f220c8d8d3a878710")
        stages = json.loads(data, object_pairs_hook=checker.unique)
        source = (checker.ROOT / "rpcs3/Emu/PBD/core/match/pbd_stage_names.h").read_text(encoding="utf-8")
        table = source.split("names{{", 1)[1].split("}};", 1)[0]
        self.assertIn(f"{len(stages)}> names" + "{{", source)
        self.assertEqual([line.strip() for line in table.splitlines() if line.strip()],
                         ["{%s, %s}," % (key, json.dumps(name)) for key, name in stages.items()])

    def test_changed_missing_or_unlisted_bytes(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            font = "test.ttf"
            text = "test.h"
            (root / font).write_bytes(b"binary\r\n")
            (root / text).write_bytes(b"text\r\n")
            files = {font: hashlib.sha256(b"binary\r\n").hexdigest(), text: hashlib.sha256(b"text\n").hexdigest()}
            self.assertEqual(checker.findings(root, set(files), files), [])
            (root / font).write_bytes(b"binary\n")
            errors = checker.findings(root, {font, "extra.png"}, files)
            self.assertTrue(any(font in e and "mismatch" in e for e in errors))
            self.assertTrue(any(text in e and "absent" in e for e in errors))
            self.assertIn("unlisted: extra.png", errors)

    def test_discover_assets_not_in_the_list(self):
        with TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()

            def write(name, data=b"asset\n"):
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root).decode().strip()

            git("init", "-q")
            write("bin/upstream.png")
            write("rpcs3/rpcs3.ico")
            write(".gitignore", b"*.ignored\n")
            git("add", "-f", "--", ".gitignore", "bin/upstream.png", "rpcs3/rpcs3.ico")
            base = git("write-tree")
            write("rpcs3/rpcs3.ico", b"replacement")
            write("rpcs3/new/brand.png")
            write(checker.FONTS + "unexpected.ignored")
            write(checker.ATLAS + "_x4.h")
            write("rpcs3/tests/example.png")
            write("tools/testdata/packet.txt")
            write("tools/example.png")
            write("tools/fixtures/sample.dat")
            write(checker.GENERATOR)
            write("tools/script.py")
            write("core/fuzz/seed.bin")
            write("docs/new.svg")
            write("rpcs3/new/code.cpp")
            git("add", "-f", "--", "rpcs3/new/brand.png")
            expected = {"rpcs3/rpcs3.ico", "rpcs3/new/brand.png", checker.ATLAS + "_x4.h", checker.FONTS + "unexpected.ignored"}
            expected.update({"rpcs3/tests/example.png", "tools/testdata/packet.txt", "tools/example.png",
                             "tools/fixtures/sample.dat", checker.GENERATOR, "core/fuzz/seed.bin", "docs/new.svg"})
            self.assertEqual(checker.candidates(root, base), expected)
            self.assertCountEqual(checker.findings(root, expected, {}), [f"unlisted: {name}" for name in expected])

    def test_glyph_sources_cover_each_sprite_once(self):
        document = json.loads((checker.ROOT / checker.LIST).read_text(encoding="utf-8"), object_pairs_hook=checker.unique)
        sources = next(group["glyphs"] for group in document["groups"] if "glyphs" in group)
        header = (checker.ROOT / (checker.ATLAS + ".h")).read_text(encoding="utf-8")
        body = header.split("enum sprite", 1)[1].split("{", 1)[1].split("sprite_count", 1)[0]
        expected = [name.strip() for name in body.split(",") if name.strip()]
        generator = (checker.ROOT / checker.GENERATOR).read_text(encoding="utf-8")
        for drawing in sources:
            self.assertIn(f"def {drawing}(", generator)
        self.assertCountEqual([name for sprites in sources.values() for name in sprites], expected)

    def test_provenance_and_digests_are_required(self):
        group = dict(kind="runtime", asset="icon", origin="not established", owner="not established", licence="not established",
                     made="not established", files={"art.ico": "a" * 64})
        self.assertEqual(checker.listed({"groups": [group]}), group["files"])
        for changed in (dict(group, kind="fixture"), dict(group, owner=" "), dict(group, files={"art.ico": "wrong"}), dict(group, files={})):
            with self.assertRaises(ValueError):
                checker.listed({"groups": [changed]})
        with self.assertRaises(ValueError):
            checker.listed({"groups": [group, group]})
        with self.assertRaises(ValueError):
            json.loads('{"art.ico":1,"art.ico":2}', object_pairs_hook=checker.unique)


if __name__ == "__main__":
    unittest.main()
