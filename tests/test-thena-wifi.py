#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline ath12k metadata checks. All fixtures are synthetic."""
import hashlib
import json
from pathlib import Path
import runpy
import struct
import subprocess
import sys
import tempfile
import unittest


TOOL = Path(__file__).resolve().parents[1] / "tools" / "check-thena-wifi.py"
inspect_files = runpy.run_path(str(TOOL))["inspect_files"]
BOARD_HEADER = b"QCA-ATH12K-BOARD\0\0\0\0"
FW_HEADER = b"QCOM-ATH12K-FW\0\0"
BASE = (b"bus=pci,vendor=17cb,device=1107,subsystem-vendor=105b,"
        b"subsystem-device=e0ee,qmi-chip-id=2,qmi-board-id=255")
DELL = BASE + b",variant=DE02"
OTHER = DELL.replace(b"e0ee", b"e0ef")


def ie(kind, data):
    return struct.pack("<II", kind, len(data)) + data + b"\0" * (-len(data) % 4)


def group(kind, *aliases, payload=b"fixture"):
    return ie(kind, b"".join(ie(0, alias) for alias in aliases) + ie(1, payload))


REGDB = group(1, b"bus=pci")


class ThenaWifiTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.board = self.root / "board-2.bin"
        self.board.write_bytes(BOARD_HEADER + group(0, DELL, OTHER) + REGDB)
        (self.root / "amss.bin").write_bytes(b"synthetic-amss")
        (self.root / "m3.bin").write_bytes(b"synthetic-m3")

    def run_cli(self, *args):
        result = subprocess.run([sys.executable, "-B", str(TOOL), str(self.root), *args],
                                capture_output=True, text=True)
        self.assertEqual(result.stderr, "")
        self.assertNotIn("fixture", result.stdout)
        self.assertNotIn(str(self.root), result.stdout)
        return result.returncode, json.loads(result.stdout)

    def test_file_hashes_and_explicit_evidence(self):
        original = {p.name: p.read_bytes() for p in self.root.iterdir()}
        exit_code, r = self.run_cli("--variant", "DE02")
        self.assertEqual(exit_code, 1)
        self.assertTrue(r["files_present"])
        self.assertEqual(r["missing_evidence"], ["qmi-chip-id", "qmi-board-id"])
        self.assertIsNone(r["exact_key"])
        self.assertEqual(r["pci_candidates"], [DELL.decode()])
        self.assertEqual(r["sources"]["REGDB"], "board-2.bin (bus=pci REGDB)")
        for name, data in original.items():
            self.assertEqual(r["files"][name]["sha256"], hashlib.sha256(data).hexdigest())
        code, r = self.run_cli("--variant", "DE02", "--qmi-chip-id", "2", "--qmi-board-id", "0xff")
        self.assertEqual(code, 0)
        self.assertEqual(r["exact_key"], DELL.decode())
        self.assertIn("Do not flash", r["warning"])
        self.assertEqual(original, {p.name: p.read_bytes() for p in self.root.iterdir()})

    def test_variant_and_qmi_cannot_be_guessed(self):
        aliases = (BASE, BASE + b",variant=DE01", DELL)
        self.board.write_bytes(BOARD_HEADER + ie(80, b"odd") + group(0, *aliases) + REGDB)
        for args in [(2, 255, None), (2, None, "DE02"), (None, 255, "DE02"),
                     (2, 1, "DE02"), (1, 255, "DE02"), (2, 255, "unknown")]:
            with self.subTest(evidence=args):
                r = inspect_files(self.root, *args)
                self.assertEqual(r["pci_candidates"], [key.decode() for key in aliases])
                self.assertIsNone(r["exact_key"])

    def test_generic_fallback_and_false_matches(self):
        generic = b"bus=pci,qmi-chip-id=2,qmi-board-id=255"
        entries = (group(0, generic, OTHER, DELL + b"\0", DELL + b"\xff",
                         DELL + b",other=field", payload=DELL) +
                   ie(0, ie(0, DELL)) + ie(0, ie(1, b"orphan")) +
                   group(0, DELL, payload=b"") + group(1, DELL))
        self.board.write_bytes(BOARD_HEADER + entries)
        (self.root / "board.bin").write_bytes(DELL)
        r = inspect_files(self.root, 2, 255, "DE02")
        self.assertEqual(r["pci_candidates"], [])
        self.assertEqual(r["board_match"], "no exact match")
        self.assertEqual(r["sources"]["REGDB"], "board-2.bin (exact REGDB)")
        self.board.write_bytes(BOARD_HEADER + group(0, BASE) + REGDB)
        self.assertIsNone(inspect_files(self.root, 2, 255, "DE02")["exact_key"])

    def test_conflicting_keys_are_ambiguous(self):
        self.board.write_bytes(BOARD_HEADER + group(0, DELL) + group(0, DELL, payload=b"other"))
        self.assertEqual(inspect_files(self.root, 2, 255, "DE02")["board_match"], "ambiguous")

    def test_regdb_and_firmware_sources(self):
        self.board.write_bytes(BOARD_HEADER + group(0, DELL))
        self.assertFalse(inspect_files(self.root)["files_present"])
        (self.root / "regdb.bin").write_bytes(b"fixture-regdb")
        self.assertEqual(inspect_files(self.root)["sources"]["REGDB"], "regdb.bin")
        (self.root / "amss.bin").unlink()
        fw = self.root / "firmware-2.bin"
        fw.write_bytes(FW_HEADER + ie(2, b"image"))
        r = inspect_files(self.root)
        self.assertEqual(r["sources"]["AMSS"], "firmware-2.bin")
        self.assertEqual(r["sources"]["M3"], "m3.bin")
        (self.root / "m3.bin").write_bytes(b"")
        self.assertFalse(inspect_files(self.root)["files_present"])
        fw.write_bytes(FW_HEADER + ie(2, b"image") + ie(3, b"m3"))
        self.assertTrue(inspect_files(self.root)["files_present"])
        fw.write_bytes(FW_HEADER + ie(2, b"image") + ie(3, b"m3")[:-1])
        self.assertFalse(inspect_files(self.root)["files_present"])

    def test_invalid_container_cannot_leak_partial_match(self):
        valid_entry = group(0, DELL)
        for bad in [b"", b"QCA-ATH12K-BOARD!", BOARD_HEADER[:-1],
                    BOARD_HEADER + valid_entry[:-1], BOARD_HEADER + valid_entry + b"x",
                    BOARD_HEADER + ie(0, ie(0, DELL) + ie(1, b"x")[:-1]),
                    BOARD_HEADER + struct.pack("<II", 0, 0xffffffff)]:
            with self.subTest(length=len(bad)):
                self.board.write_bytes(bad)
                r = inspect_files(self.root, 2, 255, "DE02")
                self.assertEqual(r["pci_candidates"], [])
                self.assertFalse(r["files_present"])
                self.assertIsNone(r["exact_key"])


if __name__ == "__main__":
    unittest.main()
