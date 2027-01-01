#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Inspect an unpacked ath12k/WCN7850/hw2.0 directory offline.

Only file metadata and matching PCI board keys leave this process. Exit 0
requires the firmware inputs and one exact key for the supplied observations.
Only supply IDs from valid QMI target capabilities. Linux qmi.c also reports
board ID 0xff when board_info_valid is false, so a log of 0xff alone is
insufficient evidence.
No result verifies signatures, RF calibration, or suitability for flashing.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct


# Linux drivers/net/wireless/ath/ath12k/{hw.h,fw.h,core.c,fw.c}.
# The NUL is part of each magic. IE headers are two LE32s, followed by
# length bytes of data and padding to the next 32-bit boundary.
BOARD_MAGIC = b"QCA-ATH12K-BOARD\0"
FW_MAGIC = b"QCOM-ATH12K-FW\0"
IE = struct.Struct("<II")
ALIGNMENT = struct.calcsize("<I")
BOARD, REGDB = 0, 1
NAME, DATA = 0, 1
AMSS_IMAGE, M3_IMAGE = 2, 3
FILES = ("amss.bin", "m3.bin", "firmware-2.bin", "board-2.bin", "regdb.bin")

# Dell NCM825A: Windows PCI\VEN_17CB&DEV_1107&SUBSYS_E0EE105B.
# Keep the exact spelling and order from __ath12k_core_create_board_name.
PCI = "bus=pci,vendor=17cb,device=1107,subsystem-vendor=105b,subsystem-device=e0ee"
KEY = re.compile(re.escape(PCI.encode()) +
                 rb",qmi-chip-id=[0-9]+,qmi-board-id=[0-9]+(?:,variant=[^,]+)?")


def aligned(size):
    return size + (-size % ALIGNMENT)


def elements(data, magic=b""):
    offset = aligned(len(magic))
    if len(data) < offset or data[:len(magic)] != magic:
        raise ValueError("invalid container magic or padding")
    view = memoryview(data)
    while offset < len(view):
        if len(view) - offset < IE.size:
            raise ValueError("incomplete IE header")
        kind, size = IE.unpack_from(view, offset)
        offset += IE.size
        if aligned(size) > len(view) - offset:
            raise ValueError("incomplete IE data or padding")
        yield kind, view[offset:offset + size]
        offset += aligned(size)


def board_keys(data):
    candidates, regulatory = [], set()
    for category, group in elements(data, BOARD_MAGIC):
        if category not in (BOARD, REGDB):
            continue
        # Several NAME aliases may precede a single DATA in the same IE.
        # A key in a payload or in a different IE cannot select this data.
        names = []
        for field, value in elements(group):
            if field == NAME:
                if KEY.fullmatch(value) or (category == REGDB and value == b"bus=pci"):
                    raw = bytes(value)
                    if raw.isascii() and raw.decode("ascii").isprintable():
                        names.append(raw.decode("ascii"))
            elif field == DATA:
                if value:
                    if category == BOARD:
                        candidates.extend(names)
                    else:
                        regulatory.update(names)
                names.clear()
    return candidates, regulatory


def inspect_files(directory, chip=None, board=None, variant=None):
    files, images = {}, set()
    candidates, regulatory = [], set()
    for name in FILES:
        try:
            data = (directory / name).read_bytes()
        except FileNotFoundError:
            files[name] = {"status": "absent"}
            continue
        except OSError:
            files[name] = {"status": "unreadable"}
            continue
        info = files[name] = {"status": "present" if data else "empty",
                              "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        if not data:
            continue
        try:
            if name == "board-2.bin":
                candidates, regulatory = board_keys(data)
            elif name == "firmware-2.bin":
                images = {kind for kind, value in elements(data, FW_MAGIC) if value}
        except ValueError as error:
            info.update(status="invalid", reason=str(error))

    def present(name):
        return name if files[name]["status"] == "present" else None

    # MHI and QMI fall back to separate files independently. WCN7850 hw2.0
    # has download_calib=false in hw.c. No extra caldata.bin is assumed.
    amss = "firmware-2.bin" if AMSS_IMAGE in images else present("amss.bin")
    m3 = "firmware-2.bin" if M3_IMAGE in images else present("m3.bin")
    missing = [label for label, value in (("qmi-chip-id", chip), ("qmi-board-id", board),
                                         ("variant", variant)) if value is None]
    target = None
    if not missing:
        target = f"{PCI},qmi-chip-id={chip},qmi-board-id={board},variant={variant}"
    # core.c permits a bus-only REGDB. Never use it, a variantless BDF,
    # or the legacy board.bin fallback as evidence of an exact board match.
    if target in regulatory:
        regdb = "board-2.bin (exact REGDB)"
    elif "bus=pci" in regulatory:
        regdb = "board-2.bin (bus=pci REGDB)"
    else:
        regdb = present("regdb.bin")
    if missing:
        match = "missing evidence"
    elif candidates.count(target) > 1:
        match = "ambiguous"
    else:
        match = "exact" if target in candidates else "no exact match"
    return {
        "files": files,
        "sources": {"AMSS": amss, "M3": m3, "REGDB": regdb},
        "files_present": all((amss, m3, regdb, present("board-2.bin"))),
        "pci_candidates": candidates,
        "missing_evidence": missing,
        "board_match": match,
        "exact_key": target if match == "exact" else None,
        "warning": "Metadata only. Calibration and firmware compatibility unverified. Do not flash.",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="unpacked ath12k/WCN7850/hw2.0")
    parser.add_argument("--qmi-chip-id", type=lambda s: int(s, 0), help="QMI chip ID with chip_info_valid")
    parser.add_argument("--qmi-board-id", type=lambda s: int(s, 0), help="QMI board ID with board_info_valid")
    parser.add_argument("--variant", help="observed board extension, e.g. DE02 from ACPI BDF_DE02")
    args = parser.parse_args()
    result = inspect_files(args.directory, args.qmi_chip_id, args.qmi_board_id, args.variant)
    print(json.dumps(result, indent=2))
    return 0 if result["files_present"] and result["board_match"] == "exact" else 1


if __name__ == "__main__":
    raise SystemExit(main())
