#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the real worker, mapping lifetime and log writer with mock IOKit and USB."""
import os
from pathlib import Path
import runpy
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
usb = root / "package/yoga-usb"
read_log = runpy.run_path(str(root / "tools/read-yoga-boot-log.py"))["read_log"]
with tempfile.TemporaryDirectory() as temp:
    work = Path(temp)
    for name in ("IOKit/IOReturn.h", "IOKit/IODeviceMemory.h", "IOKit/IOLib.h",
                 "IOKit/IOBufferMemoryDescriptor.h", "IOKit/IOService.h",
                 "IOKit/IODeviceTreeSupport.h", "kern/thread.h", "kern/task.h",
                 "pexpert/pexpert.h", "libkern/c++/OSData.h", "libkern/c++/OSIterator.h",
                 "libkern/c++/OSDictionary.h"):
        (work / name).parent.mkdir(parents=True, exist_ok=True)
        (work / name).touch()
    source = (usb / "YogaUsbTransport.cpp").read_text()
    start = source.index("    uint64_t ticks;", source.index("uint64_t xhci_now_us(void)"))
    source = source[:start] + "    return 1;\n" + source[source.index("\n}", start):]
    start = source.index('extern "C" void yoga_clock_sample(void)')
    (work / "transport.cpp").write_text(source[:start] + source[source.index("void yogaSampleReport()", start):])
    test = work / "test"
    log = work / "snapshot.bin"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Werror",
                    "-I", str(work), "-I", str(usb), str(root / "tests/yoga-worker.cpp"),
                    "-o", str(test)], check=True)
    output = subprocess.check_output([str(test), str(log)])
    assert b"Yoga sampler: report=46 complete" in output
    data = bytearray(log.read_bytes())
    seq, panic, text = read_log(data)
    assert (seq, panic) == (146, 1) and b"Yoga first panic: host sample" in text
    data[515 * 4096] ^= 1
    seq, panic, text = read_log(data)
    assert (seq, panic) == (145, 0)
    assert b"Yoga writer: tick=94 report=46 phase=11" in text
    assert b"Yoga writer: tick=240 report=46 phase=11 aks_paced=0 missed=0 prev_save_us=0" in text
    aks_rows = [line.split(b"Yoga AKS: ")[1] for line in text.splitlines() if b"Yoga AKS: " in line]
    assert aks_rows == [
        b"opens=1 calls=2 user_miss=1 unsupported=0 errors=0 repeated=0",
        b"opens=1 calls=4 user_miss=1 unsupported=2 errors=0 repeated=1",
    ]
    for tick, stage in [(90,0), (94,1), (112,2), (240,3)]:
        row = next(x for x in text.splitlines() if f"Yoga writer: tick={tick} ".encode() in x)
        assert f"critical_pid={173 if stage else 0} critical_stage={stage}".encode() in row
    print("PASS: independent writer during stalled report 46, 61 samples, panic retry and CRC recovery")


def verify_absentd_standin(repo_root: Path) -> None:
    import hashlib
    import re
    import struct
    import uuid
    import zlib

    patch_text = (repo_root / "patches/xnu/yoga-macos-startup.patch").read_text()
    assert '"/private/var/ngpu/bin/unixnu-absentd"' in patch_text
    assert '"/Library/User Template/Non_localized/.skipbuddy"' in patch_text

    m_sz = re.search(r"^\+#define YOGA_ABSENTD_RAW_SIZE (\d+)U$", patch_text, re.M)
    assert m_sz, "Missing YOGA_ABSENTD_RAW_SIZE"
    expected_sz = int(m_sz.group(1))

    m_zlib = re.search(
        r"^\+static const uint8_t yoga_absentd_zlib\[\d+\] = \{\n(.*?)^\+\};",
        patch_text, re.M | re.S,
    )
    assert m_zlib, "Missing yoga_absentd_zlib"
    comp = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", m_zlib.group(1)))
    raw = zlib.decompress(comp)
    assert len(raw) == expected_sz == 53680
    assert hashlib.sha256(raw).hexdigest() == "ebb8f96a0459824ba1c321810765f4e6cc96a61b37f7aa6ca8f84bc3515f055f"

    m_tc = re.search(
        r"yoga_absentd_tc_module\[48\].*?= \{\n(.*?)^\+\t\t\};",
        patch_text, re.M | re.S,
    )
    assert m_tc, "Missing yoga_absentd_tc_module"
    tc_bytes = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", m_tc.group(1)))
    assert len(tc_bytes) == 48

    cdhash_hex = "9405397f678603e4794f2483879be88df7cb6f5c"
    if Path("/usr/bin/codesign").is_file():
        with tempfile.TemporaryDirectory() as td:
            bin_path = Path(td) / "unixnu-absentd"
            bin_path.write_bytes(raw)
            bin_path.chmod(0o755)
            subprocess.run(["/usr/bin/codesign", "--verify", "--strict", str(bin_path)], check=True)
            info = subprocess.run(
                ["/usr/bin/codesign", "--display", "--verbose=4", str(bin_path)],
                check=True, capture_output=True, text=True,
            ).stderr
            assert re.search(r"^Identifier=org\.unixnu\.absentd$", info, re.M), info
            assert re.search(r"^Format=Mach-O thin \(arm64e\)$", info, re.M), info
            assert re.search(r"^Page size=4096$", info, re.M), info
            m_cd = re.search(r"^CDHash=([0-9a-f]{40})$", info, re.M)
            assert m_cd and m_cd.group(1) == cdhash_hex, info

    ident = uuid.uuid5(uuid.NAMESPACE_URL, "org.unixnu.owner:" + cdhash_hex).bytes
    expected_tc = struct.pack("<I16sI", 2, ident, 1) + bytes.fromhex(cdhash_hex) + bytes([2, 0, 0, 0])
    assert tc_bytes == expected_tc, "TrustCache v2 module mismatch"


verify_absentd_standin(root)
