#!/bin/sh
# SPDX-License-Identifier: MIT
# Read-only snapshot for a person at the console. Run with /bin/sh on macOS.
# No network traffic or file writes. Report counts and a small set of
# capabilities only. Do not print addresses, SSIDs, service names or ioreg.
PATH=/usr/bin:/bin:/usr/sbin:/sbin
export PATH
LC_ALL=C
export LC_ALL
if [ "$(uname -s)" != Darwin ]; then
    echo 'Run from macOS Terminal on the machine being tested.' >&2
    exit 1
fi
version=$(sw_vers -buildVersion 2>/dev/null) || version=unknown
case "$version" in ''|*[!A-Za-z0-9]*) version=unknown ;; esac
printf 'macOS_build=%s\n' "$version"
# Read only named switches, as this login session. A missing value is
# distinct from an explicit zero. Never print the raw defaults response.
switch_value() {
    label=$1
    shift
    if setting=$(defaults "$@" 2>/dev/null); then
        case "$setting" in
            1|YES|true) value=1 ;;
            0|NO|false) value=0 ;;
            *) value=unknown ;;
        esac
    else
        value=unset_or_unavailable
    fi
    printf '%s=%s\n' "$label" "$value"
}
switch_value trackpad_clicking read com.apple.AppleMultitouchTrackpad Clicking
switch_value trackpad_secondary read com.apple.AppleMultitouchTrackpad TrackpadRightClick
switch_value tap_behavior read NSGlobalDomain com.apple.mouse.tapBehavior
switch_value tap_behavior_host -currentHost read NSGlobalDomain com.apple.mouse.tapBehavior
for field in hw.ncpu hw.memsize hw.pagesize hw.perflevel0.physicalcpu; do
    n=$(sysctl -n "$field" 2>/dev/null) || n=unknown
    case "$n" in ''|*[!0-9]*) n=unknown ;; esac
    printf '%s=%s\n' "$field" "$n"
done
# -d 1 lists each matching root, with no property dump. A zero is an
# observation about this class only. Drivers may use private class names.
for cls in IOEthernetInterface IO80211Interface IO80211Controller IOUSBHostDevice \
           IOUSBHostInterface AppleUSBXHCI IOHIDDevice AppleMultitouchDevice \
           AppleMultitouchDriver AppleMultitouchTrackpadHIDEventDriver \
           AppleMultitouchDeviceUserClient DellThenaHID IOFramebuffer IOAccelerator IOGPU \
           IOPMPowerSource IOAudioEngine IOBluetoothHCIController; do
    if nodes=$(ioreg -p IOService -r -c "$cls" -d 1 2>/dev/null); then
        count=$(printf '%s\n' "$nodes" | awk '/[+]\-o / {n++} END {print n+0}')
    else
        count=unknown
    fi
    printf '%s=%s\n' "$cls" "$count"
done
# Detect the actual provider of the Ethernet interface. Count only the
# child named en0 in this controller's subtree, without dumping properties.
if tree=$(ioreg -p IOService -r -c YogaEthernet -d 2 -w 0 2>/dev/null); then
    printf '%s\n' "$tree" | awk '
        /[+]-o en0[[:space:]]+<class IOEthernetInterface[, >]/ {n++}
        END {print "yoga_ethernet_en0=" n+0}'
else
    echo 'yoga_ethernet_en0=unknown'
fi
# Count registered interfaces. en0 may be a TimeSync placeholder.
if all=$(ifconfig -l 2>/dev/null); then
    printf '%s\n' "$all" | awk '{
        for(i=1; i<=NF; i++){
            if($i ~ /^en[0-9]+$/)e++
            if($i ~ /^awdl[0-9]+$/)a++
        }
    } END {printf "en_count=%d awdl_count=%d\n",e+0,a+0}'
else
    echo 'en_count=unknown awdl_count=unknown'
fi
if hw=$(networksetup -listallhardwareports 2>/dev/null); then
    printf '%s\n' "$hw" | awk '/^Hardware Port: (Wi-Fi|AirPort)$/ {n++} END {print "wifi_ports=" n+0}'
else
    echo 'wifi_ports=unknown'
fi
if launchctl print system/org.x1e.wifi.supplicant >/dev/null 2>&1; then
    echo 'yoga_supplicant=registered'
else
    echo 'yoga_supplicant=not_observed'
fi
if route -n get default >/dev/null 2>&1; then
    echo 'ipv4_default_route=present'
else
    echo 'ipv4_default_route=not_observed'
fi
echo 'Counts do not prove driver ownership, association, Internet access or gesture support.'
