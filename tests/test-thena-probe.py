#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the Aqua login and manual probe in disposable homes, offline."""
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
import unittest


TOOLS = Path(__file__).resolve().parents[1] / "tools"
PROBE = TOOLS / "thena-wifi-probe.sh"
LABEL = "org.unixnu.thena.wifi-probe"
INSTALLED = "/private/var/ngpu/bin/thena-wifi-probe.sh"
REV = "0123456789abcdef0123456789abcdef01234567"
UTC = "20270102T030405Z"
BAR = "Thena WLAN w3 reason=ok dwc=3538302a attempted=1 borrowed=1 ep_write=1 ep_restored=1 atu_restored=1"
DMA = "Thena WLAN alloc32 purpose=mhi-sbl requested_bytes=524288 result=failed segment_bytes=0 released=0 dma=0"

# Only the probe's own filesystem operations use native commands. Reject
# unexpected arguments, including power changes and queries against en0.
COMMANDS = "uname id date sw_vers sysctl ioreg networksetup ifconfig route pgrep launchctl"
MOCK = r"""#!/bin/sh
case "${0##*/} $*" in
    'uname -s') echo Darwin ;;
    'id -u') echo "${TEST_UID:-501}" ;;
    'date -u +%Y%m%dT%H%M%SZ') echo "$UTC" ;;
    'sw_vers -productVersion') echo 26.2 ;;
    'sw_vers -buildVersion') echo 26C5035r ;;
    'sysctl -n kern.thena_revision')
        [ "$REV" != missing ] || exit 1
        printf '%s\n' "$REV" ;;
    'sysctl -n kern.thena_wlan') cat "$BIN/wlan" ;;
    'sysctl -b debug.x1e_wifi_stats'|'launchctl print system/org.x1e.wifi.supplicant') echo PRIVATE ;;
    'pgrep -x airportd') echo 123 ;;
    'pgrep -x WiFiAgent') exit 1 ;;
    'pgrep -x wpa_supplicant') exit 2 ;;
    'ioreg -p IOService -r -c YogaEthernet -d 2 -w 0')
        echo '  +-o en0  <class IOEthernetInterface, id PRIVATE>' ;;
    'ioreg -p IOService -r -c IO80211Controller -d 1 -w 0') exit 1 ;;
    'ioreg -p IOService -r -c '*' -d 1 -w 0') echo '+-o PRIVATE <class PRIVATE>' ;;
    'networksetup -listallhardwareports')
        case "$PORTS" in
            error) echo 'An error occurred: PRIVATE'; exit 0 ;;
            failed) exit 1 ;;
        esac
        printf 'Hardware Port: Ethernet\nDevice: en0\nEthernet Address: 02:00:00:00:00:01\n'
        case "$PORTS" in
            wifi) printf 'Hardware Port: Wi-Fi\nDevice: en7\nHardware Port: AirPort\nDevice: en9\n' ;;
            malformed) printf 'Hardware Port: Wi-Fi\nDevice: PRIVATE\n' ;;
        esac ;;
    'networksetup -getairportpower en7') echo 'Wi-Fi Power (en7): On' ;;
    'networksetup -getairportpower en9') echo 'AirPort Power (en9): Off' ;;
    'ifconfig -l') echo 'lo0 en0 awdl0 en7 PRIVATE' ;;
    'ifconfig en0') echo 'status: inactive' ;;
    'ifconfig en7') printf 'status: active\ninet 192.0.2.5\ninet6 2001:db8::5\nssid PRIVATE\n' ;;
    'route -n get default') printf 'gateway: 192.0.2.1\ninterface: en7\n' ;;
    *) echo "${0##*/} $*" >> "$BIN/unexpected"; exit 1 ;;
esac
"""


class ProbeTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.bin = Path(tmp.name)
        self.home = self.bin / "PRIVATE home"
        self.home.mkdir()
        self.logs = self.home / "Thena-WiFi-Logs"
        self.shortcut = self.home / "WiFi-Probe.command"
        self.wlan = self.bin / "wlan"
        self.wlan.write_text(BAR + "\n" + DMA + "\n")
        for name in COMMANDS.split():
            self.mock(name, MOCK)
        if sys.platform != "darwin":
            # GNU ln spells BSD ln -h (no dereference) as -n.
            self.mock("ln", '#!/bin/sh\n[ "$1" = -h ] && exec /bin/ln -n "$2" "$3"\n')
        source = PROBE.read_text()
        path = "PATH=/usr/bin:/bin:/usr/sbin:/sbin"
        self.assertEqual(source.count(path), 1)
        self.script = self.bin / PROBE.name
        self.script.write_text(source.replace(path, 'PATH="$BIN":' + path.split("=")[1]))

    def mock(self, name, text):
        tool = self.bin / name
        tool.write_text(text)
        tool.chmod(0o700)

    def invoke(self, *args, rev=REV, ports="wifi", success=True, **extra):
        env = dict(HOME=str(self.home), BIN=str(self.bin), TMPDIR=str(self.bin),
                   REV=rev, UTC=UTC, PORTS=ports, **extra)
        p = subprocess.run(["/bin/sh", str(self.script), *args], env=env, cwd=self.bin,
                           text=True, capture_output=True)
        self.assertEqual(p.returncode == 0, success, p.stderr)
        self.assertFalse((self.bin / "unexpected").exists())
        self.assertNotIn("PRIVATE", p.stdout + p.stderr)
        if success:
            self.assertEqual(p.stderr, "")
        return p.stdout

    def sample(self, arg="--manual", rev=REV, **options):
        before = set(self.logs.glob("*.log"))
        output = self.invoke(*([arg] if arg else []), rev=rev, **options)
        path, = set(self.logs.glob("*.log")) - before
        trigger = "login" if arg == "--login" else "manual"
        self.assertRegex(path.name, rf"^{rev}-{UTC}-{trigger}-[A-Za-z0-9]+\.log$")
        self.assertEqual(output, "" if trigger == "login" else f"Saved ~/Thena-WiFi-Logs/{path.name}\n")
        self.assertEqual(self.logs.stat().st_mode & 0o777, 0o700)
        self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        self.assertFalse(list(self.logs.glob(".*")))
        data = path.read_text()
        self.assertTrue(data.startswith(f"format=thena-wifi-v1\nrevision={rev}\ncaptured_utc={UTC}\ntrigger={trigger}\n"))
        self.assertTrue(data.endswith("\nresult=complete\n"))
        for private in ("PRIVATE", "02:00:00:00:00:01", "192.0.2.", "2001:db8:", str(self.bin)):
            self.assertNotIn(private, data)
        return data

    def test_agent_relogin_and_same_second(self):
        agent = plistlib.loads((TOOLS / (LABEL + ".plist")).read_bytes())
        self.assertEqual(agent, dict(Label=LABEL, ProgramArguments=["/bin/sh", INSTALLED, "--login"],
                                     LimitLoadToSessionType="Aqua", RunAtLoad=True))
        old = self.home / "log.txt"
        old.write_text("PRIVATE")
        self.assertIn("shortcut=created", self.sample("--login"))
        self.assertEqual(self.shortcut.stat().st_mode & 0o777, 0o700)
        self.assertEqual(self.shortcut.read_text(), f"#!/bin/sh\nexec /bin/sh {INSTALLED} --manual\n")
        self.shortcut.write_text("PRIVATE")
        self.assertIn("shortcut=present", self.sample("--login"))
        self.sample()
        self.sample(arg=None)
        self.assertEqual(len(list(self.logs.glob("*.log"))), 4)
        self.assertEqual((old.read_text(), self.shortcut.read_text()), ("PRIVATE", "PRIVATE"))

    def test_rollback_and_revision(self):
        for rev in ("missing", "", REV[:7], REV.upper(), REV + "0", REV + "-dirty", "../PRIVATE"):
            with self.subTest(rev=rev):
                self.assertEqual(self.invoke("--login", rev=rev), "")
                self.invoke("--manual", rev=rev, success=False)
        self.invoke("--manual", TEST_UID="0", success=False)
        self.assertFalse(list(self.home.iterdir()))
        self.sample(rev="unversioned")
        self.assertFalse(self.shortcut.exists())

    def test_ports_and_services(self):
        rows = self.sample().splitlines()
        for line in (BAR, DMA, "wlan_boot_rows=2", "wifi_ports=2", "wifi_device=en7 wifi_power=on",
                     "wifi_device=en9 wifi_power=off", "en_count=2 awdl_count=1",
                     "interface=en7 status=active ipv4=1 ipv6=1", "ipv4_default_route=present interface=en7",
                     "IO80211Controller=unknown", "yoga_ethernet_en0=1", "airportd=running",
                     "WiFiAgent=not_observed", "wpa_supplicant=unknown", "yoga_supplicant=registered",
                     "x1e_wifi_stats=readable"):
            self.assertIn(line, rows)
        for ports, n, state in (("ethernet", "0", "no_port"), ("malformed", "1", "unknown"),
                                ("error", "unknown", "unknown"), ("failed", "unknown", "unknown")):
            with self.subTest(ports=ports):
                data = self.sample(ports=ports)
                self.assertIn(f"wifi_ports={n}\nwifi_power={state}\n", data)
                self.assertNotIn("wifi_device=", data)

    def test_lowmem_rows(self):
        rows = ("Thena WLAN lowmem pmap_first=80000 array_first=890000 max=fffff\n"
                "Thena WLAN lowmem purpose=page pages=1 managed=1 radix=1 mapped=1\n"
                "Thena WLAN lowmem purpose=mhi-sbl pages=128 managed=128 radix=128 mapped=127\n")
        self.wlan.write_text(rows + "Thena WLAN lowmem key=PRIVATE\n")
        self.assertIn(rows + "wlan_boot_rows=3\nwlan_invalid_rows=1\n", self.sample())

    def test_unavailable_invalid_and_long_oid(self):
        self.wlan.write_text("")
        self.assertIn("wlan_boot_rows=unavailable", self.sample())
        # Feed more than one exec argument vector's worth of lines via a file.
        n = os.sysconf("SC_ARG_MAX") // len(BAR) + 1
        self.wlan.write_text((BAR + "\n") * n + "Thena WLAN SSID=PRIVATE\nPRIVATE\n" + DMA + "\n")
        data = self.sample()
        self.assertEqual(data.count(BAR + "\n"), n)
        self.assertIn(f"{DMA}\nwlan_boot_rows={n + 1}\nwlan_invalid_rows=2\n", data)

    def test_symlinks_and_collision(self):
        target = self.bin / "target"
        target.mkdir()
        self.logs.symlink_to(target)
        self.invoke("--login", success=False)
        self.logs.unlink()
        self.shortcut.symlink_to(target)
        self.assertIn("shortcut=present", self.sample("--login"))
        self.assertTrue(self.shortcut.is_symlink())
        # Force a known final name that is already a dangling symlink.
        dest = self.logs / f"{REV}-{UTC}-manual-COLLIDE.log"
        dest.symlink_to(target / "absent")
        self.mock("mktemp", '#!/bin/sh\nf="$HOME/Thena-WiFi-Logs/.probe.COLLIDE"\n: > "$f"\necho "$f"\n')
        self.invoke("--manual", success=False)
        self.assertTrue(dest.is_symlink())
        self.assertFalse(list(target.iterdir()))
        self.assertFalse(list(self.logs.glob(".*")))


if __name__ == "__main__":
    unittest.main()
