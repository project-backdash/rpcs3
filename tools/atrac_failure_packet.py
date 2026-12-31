"""Read one packet the decoder rejected from a native log or a problem-report JSONL bundle.

Writes it as the file tools/atrac_au_replay.cpp reads. The file holds that packet only, not the packets the
decoder saw before it, so a different offline result is a lead to investigate. Existing output files are never
replaced. Record schema 1 also carried a second copy of the access unit, read from guest memory; schema 2 does not.
"""
import argparse
import json
from pathlib import Path
import re
import struct

MARKER = "PBD ATRAC failure: "


def candidates(text):
    for line in text.splitlines():
        # A bundle stores each attachment as one JSON object, with escaped log newlines.
        if line.startswith("{"):
            try:
                obj = json.loads(line)
            except ValueError:
                obj = None
            if isinstance(obj, dict) and obj.get("type") == "atrac_failure":
                yield obj
                continue
            if isinstance(obj, dict) and isinstance(obj.get("content"), str):
                yield from candidates(obj["content"])
                continue
        if MARKER in line:
            try:
                yield json.loads(line.split(MARKER, 1)[1])
            except ValueError:
                yield None


def records(text):
    for row in candidates(text):
        yield validate(row)


def selected_record(text, position):
    for index, row in enumerate(candidates(text), 1):
        if index == position:
            return validate(row)
    raise ValueError("requested record not present")


def validate(row):
    schema = row.get("schema") if isinstance(row, dict) else None
    if not isinstance(row, dict) or row.get("type") != "atrac_failure" or type(schema) is not int or schema not in (1, 2):
        raise ValueError("not an ATRAC failure record")
    for name, low, high in [("record", 1, 4), ("limit", 4, 4), ("guest", 0, 0xffffffff),
                            ("handle", 1, 0xffffffff), ("unit_length", 0, 0xffffffff),
                            ("packet_length", 1, 8192), ("command", 0, 0xffffffffffffffff),
                            ("ffmpeg_error", -0x80000000, -1), ("channels", 1, 8)]:
        if type(row.get(name)) is not int or not low <= row[name] <= high:
            raise ValueError("invalid " + name)
    if row.get("rate") not in (44100, 48000) or row.get("ats_bytes") not in (0, 8):
        raise ValueError("invalid packet configuration")
    if row.get("sample_time") != "after_send_error":
        raise ValueError("unknown sampling time")
    copies = [("unit_hex", 8200), ("packet_hex", 8192)] if schema == 1 else [("packet_hex", 8192)]
    for name, maximum in copies:
        value = row.get(name)
        if not isinstance(value, str) or len(value) > maximum * 2 or not re.fullmatch(r"(?:[0-9a-f]{2})*", value):
            raise ValueError("invalid " + name)
    if row.get("packet_complete") is not True or len(row["packet_hex"]) != 2 * row["packet_length"]:
        raise ValueError("incomplete copied packet")
    if schema == 1 and row.get("unit_complete") is True and (row.get("unit_readable") is not True or
                                                          len(row["unit_hex"]) != 2 * row["unit_length"]):
        raise ValueError("inconsistent source unit")
    return row


def export(row, destination):
    row = validate(row)
    payload = bytes.fromhex(row["packet_hex"])
    data = b"PBDATR01" + struct.pack("<IIIIi", row["rate"], row["channels"], row["packet_length"],
                                       len(payload), row["ffmpeg_error"]) + payload
    with Path(destination).open("xb") as output:
        output.write(data)
    return len(payload)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--record", type=int, default=1, help="one-based record position in the input")
    args = parser.parse_args()
    try:
        row = selected_record(args.input.read_text(encoding="utf-8-sig"), args.record)
        size = export(row, args.output)
        print(json.dumps({"bytes": size, "ffmpeg_version": row.get("ffmpeg_version"),
                          "history": "absent; isolated packet only", "record": args.record}))
    except (OSError, ValueError) as error:
        parser.exit(2, str(error) + "\n")


if __name__ == "__main__":
    main()
