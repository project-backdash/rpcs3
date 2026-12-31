"""Packet attachment and export checks. Native recorder fixtures are in atrac_failure_test.cpp."""
import copy
import json
from pathlib import Path
import struct
import tempfile
import unittest

from atrac_failure_packet import MARKER, export, records, selected_record, validate

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tools/testdata/atrac_failure_error.txt"


class FailurePacket(unittest.TestCase):
    def setUp(self):
        self.text = FIXTURE.read_text(encoding="utf-8")
        self.row = next(records(self.text))

    def test_full_688_byte_error_record_survives_report_attachment(self):
        bundle = json.dumps({"name": "runs/1/RPCS3.log", "encoding": "utf8", "content": self.text})
        self.assertEqual(list(records(bundle)), [self.row])
        self.assertEqual(bytes.fromhex(self.row["packet_hex"]), bytes(i % 256 for i in range(688)))
        self.assertEqual(self.row["unit_hex"], self.row["packet_hex"])
        self.assertEqual(self.row["ps3_error"], 0x80612281)

    def test_dedicated_jsonl_and_its_report_attachment_export_the_same_record(self):
        text = json.dumps(self.row) + "\n"
        self.assertEqual(list(records(text)), [self.row])
        bundle = json.dumps({"name": "runs/1/atrac-failure.jsonl", "encoding": "utf8", "content": text})
        self.assertEqual(list(records(bundle)), [self.row])
        with self.assertRaises(ValueError):
            list(records(json.dumps({**self.row, "packet_complete": False}) + "\n"))

    def test_export_is_exact_and_does_not_replace_evidence(self):
        with tempfile.TemporaryDirectory() as temp:
            out = Path(temp) / "unit.pbdau"
            self.assertEqual(export(self.row, out), 688)
            expected = b"PBDATR01" + struct.pack("<IIIIi", 48000, 2, 688, 688, -1094995529)
            self.assertEqual(out.read_bytes(), expected + bytes(i % 256 for i in range(688)))
            with self.assertRaises(FileExistsError):
                export(self.row, out)

    def test_only_the_selected_record_must_be_complete(self):
        metadata = json.dumps({"type": "atrac_failure", "schema": 3, "record": 2})
        text = "\n".join([json.dumps(self.row), metadata, json.dumps(self.row)])
        self.assertEqual(selected_record(text, 1), self.row)
        self.assertEqual(selected_record(text, 3), self.row)
        for index in (0, 2, 4):
            with self.assertRaises(ValueError):
                selected_record(text, index)

    def test_incomplete_or_invalid_packet_is_refused(self):
        for key, value in [("packet_hex", "01"), ("packet_hex", "GG" * 688), ("packet_complete", False),
                           ("packet_length", 8193), ("record", 5), ("record", True), ("limit", 5),
                           ("ffmpeg_error", 0), ("rate", 1), ("channels", 0), ("command", -1)]:
            with self.subTest(key=key, value=str(value)[:30]):
                row = copy.deepcopy(self.row)
                row[key] = value
                with self.assertRaises(ValueError):
                    validate(row)

    def test_source_and_packet_are_not_conflated(self):
        row = copy.deepcopy(self.row)
        row.update(unit_readable=False, unit_complete=False, unit_hex="")
        self.assertEqual(validate(row)["packet_hex"], self.row["packet_hex"])
        row.update(unit_readable=True, unit_complete=True, ats_bytes=8,
                   unit_length=696, unit_hex="0fd0000000000000" + self.row["unit_hex"])
        self.assertEqual(len(bytes.fromhex(validate(row)["unit_hex"])), 696)

    def test_schema_2_record_without_the_unit_copy_exports_the_same_packet(self):
        row = {key: value for key, value in self.row.items() if key not in ("unit_readable", "unit_complete", "unit_hex")}
        row["schema"] = 2
        self.assertEqual(list(records("E cellAtracXdec: " + MARKER + json.dumps(row) + "\n")), [row])
        with tempfile.TemporaryDirectory() as temp:
            self.assertEqual(export(row, Path(temp) / "unit.pbdau"), 688)
            export(self.row, Path(temp) / "schema-1.pbdau")
            self.assertEqual((Path(temp) / "unit.pbdau").read_bytes(), (Path(temp) / "schema-1.pbdau").read_bytes())
        for schema in (0, 3, True, "2"):
            with self.subTest(schema=schema), self.assertRaises(ValueError):
                validate({**row, "schema": schema})

    def test_truncated_json_is_not_exported_as_complete_evidence(self):
        with self.assertRaises(ValueError):
            list(records(self.text.rstrip()[:-8]))


if __name__ == "__main__":
    unittest.main()
