#!/bin/sh
# org.unixnu.thena.wifi-probe
# SPDX-License-Identifier: MIT
# One local snapshot per Aqua login or explicit invocation. No root, scanning,
# power changes, traffic, background loop, retention policy or log.txt writes.
set -efu
PATH=/usr/bin:/bin:/usr/sbin:/sbin
LC_ALL=C
export PATH LC_ALL
umask 077

fail() { printf '%s\n' "$1" >&2; exit 1; }
case "${1:---manual}" in
    --login) trigger=login ;;
    --manual) trigger=manual ;;
    *) fail 'Usage: /bin/sh thena-wifi-probe.sh [--manual|--login]' ;;
esac
[ "$(uname -s)" = Darwin ] || fail 'Run on the Latitude in macOS.'
# A Data volume can outlive its EFI. RunAtLoad on a rollback without the
# read-only OID must stay quiet. Never label samples from a file on disk.
revision=$(sysctl -n kern.thena_revision 2>/dev/null) || revision=
case "$revision" in
    unversioned) ;;
    *[!a-f0-9]*) revision= ;;
    *) [ "${#revision}" = 40 ] || revision= ;;  # Full Git SHA-1
esac
if [ -z "$revision" ]; then
    [ "$trigger" != login ] || exit 0
    fail 'This kernel does not report a valid kern.thena_revision.'
fi
[ "$(id -u)" != 0 ] || fail 'Run in the desktop account without sudo.'
case "${HOME-}" in /*) ;; *) fail 'Missing home directory.' ;; esac
[ -d "$HOME" ] && [ "$HOME" != / ] || fail 'No user home directory.'
dir="$HOME/Thena-WiFi-Logs"
[ -d "$dir" ] || mkdir -m 700 "$dir" || [ -d "$dir" ] || fail 'Cannot create log directory.'
[ ! -L "$dir" ] && [ -O "$dir" ] || fail 'Expected a private, owned log directory.'
when=$(date -u '+%Y%m%dT%H%M%SZ')
tmp=$(mktemp "$dir/.probe.XXXXXXXX")
trap 'rm -f "$tmp"' EXIT
trap 'exit 1' HUP INT TERM
dest="$dir/$revision-$when-$trigger-${tmp##*.}.log"

# The shortcut is constant across versions. A conflict is harmless and is
# reported in the sample. Never replace a symlink or an existing user file.
shortcut() {
    path="$HOME/WiFi-Probe.command"
    [ ! -L "$path" ] && [ ! -e "$path" ] || { echo present; return; }
    file=$(mktemp "$dir/.launcher.XXXXXXXX") || { echo failed; return; }
    if printf '%s\n' '#!/bin/sh' 'exec /bin/sh /private/var/ngpu/bin/thena-wifi-probe.sh --manual' >"$file" &&
       chmod 700 "$file" && ln -h "$file" "$path" 2>/dev/null; then
        echo created
    else
        echo failed
    fi
    rm -f "$file"
}

boot() {
    for key in productVersion buildVersion; do
        value=$(sw_vers "-$key" 2>/dev/null) || value=unknown
        case "$value" in ''|*[!a-zA-Z0-9.]*) value=unknown ;; esac
        printf 'macOS_%s=%s\n' "$key" "$value"
    done
    # Only the board's formatted WLAN rows are exported by this OID. Do
    # not read the console, boot arguments or any other process's log.
    if rows=$(sysctl -n kern.thena_wlan 2>/dev/null) && [ -n "$rows" ]; then
        printf '%s\n' "$rows" | awk '
          /^Thena WLAN ((pins|pcie4|fabric|parf|rp|atu|ep|mem|w3|mhi|bhi|dma32|alloc32|lowmem) |(enumerated|stop|capture)=)[A-Za-z0-9_ :=.+-]+$/ &&
            tolower($0) !~ / (ssid|bssid|ip|mac|password|key)=/ { print; count++; next }
          NF { invalid++ }
          END { print "wlan_boot_rows=" count+0; print "wlan_invalid_rows=" invalid+0 }'
    else
        echo 'wlan_boot_rows=unavailable'
    fi
}

drivers() {
    for cls in IOEthernetInterface IO80211Interface IO80211Controller YogaEthernet \
               X1EWifi X1EWifiInterface X1EWifiUserClient X1EEthernet; do
        if roots=$(ioreg -p IOService -r -c "$cls" -d 1 -w 0 2>/dev/null); then
            n=$(printf '%s\n' "$roots" | awk '/[+]-o / {n++} END {print n+0}')
        else
            n=unknown
        fi
        printf '%s=%s\n' "$cls" "$n"
    done
    if tree=$(ioreg -p IOService -r -c YogaEthernet -d 2 -w 0 2>/dev/null); then
        printf '%s\n' "$tree" | awk '
          /[+]-o en0[[:space:]]+<class IOEthernetInterface[, >]/ {n++}
          END {print "yoga_ethernet_en0=" n+0}'
    else
        echo 'yoga_ethernet_en0=unknown'
    fi
}

ports() {
    # Do not infer a Wi-Fi adapter from en0 or the presence of airportd.
    # networksetup sometimes returns success with an error in stdout.
    if hw=$(networksetup -listallhardwareports 2>/dev/null) &&
       printf '%s\n' "$hw" | grep -q '^Hardware Port: '; then
        count=$(printf '%s\n' "$hw" | awk '/^Hardware Port: (Wi-Fi|AirPort)$/ {n++} END {print n+0}')
        devices=$(printf '%s\n' "$hw" | awk '
          /^Hardware Port: / {wifi=($0 ~ /^Hardware Port: (Wi-Fi|AirPort)$/)}
          wifi && /^Device: en[0-9]+$/ {print $2; wifi=0}')
        printf 'wifi_ports=%s\n' "$count"
        if [ "$count" = 0 ]; then
            echo 'wifi_power=no_port'
        elif [ -z "$devices" ]; then
            echo 'wifi_power=unknown'
        fi
        for dev in $devices; do
            state=unknown
            if power=$(networksetup -getairportpower "$dev" 2>/dev/null); then
                case "$power" in
                    *" ($dev): On") state=on ;;
                    *" ($dev): Off") state=off ;;
                esac
            fi
            printf 'wifi_device=%s wifi_power=%s\n' "$dev" "$state"
        done
    else
        echo 'wifi_ports=unknown'
        echo 'wifi_power=unknown'
    fi
    if all=$(ifconfig -l 2>/dev/null); then
        devices=$(printf '%s\n' "$all" | awk '{for(i=1;i<=NF;i++) if($i ~ /^en[0-9]+$/) print $i}')
        printf '%s\n' "$all" | awk '{
          for(i=1;i<=NF;i++) {
            if($i ~ /^en[0-9]+$/) e++
            if($i ~ /^awdl[0-9]+$/) a++
          }
        } END { printf "en_count=%d awdl_count=%d\n",e+0,a+0 }'
        for dev in $devices; do
            if link=$(ifconfig "$dev" 2>/dev/null); then
                printf '%s\n' "$link" | awk -v dev="$dev" '
                  BEGIN {state="unknown"}
                  $1=="status:" && $2 ~ /^(active|inactive)$/ {state=$2}
                  $1=="inet" {v4=1}
                  $1=="inet6" {v6=1}
                  END {printf "interface=%s status=%s ipv4=%d ipv6=%d\n",dev,state,v4+0,v6+0}'
            else
                printf 'interface=%s status=unknown ipv4=unknown ipv6=unknown\n' "$dev"
            fi
        done
    else
        echo 'en_count=unknown awdl_count=unknown'
    fi
    if route=$(route -n get default 2>/dev/null); then
        printf '%s\n' "$route" | awk '
          BEGIN {dev="other"}
          $1=="interface:" && $2 ~ /^en[0-9]+$/ {dev=$2}
          END {print "ipv4_default_route=present interface=" dev}'
    else
        echo 'ipv4_default_route=not_observed'
    fi
}

services() {
    for proc in airportd WiFiAgent wpa_supplicant; do
        if pgrep -x "$proc" >/dev/null 2>&1; then
            state=running
        elif [ "$?" = 1 ]; then
            state=not_observed
        else
            state=unknown
        fi
        printf '%s=%s\n' "$proc" "$state"
    done
    if launchctl print system/org.x1e.wifi.supplicant >/dev/null 2>&1; then
        echo 'yoga_supplicant=registered'
    else
        echo 'yoga_supplicant=not_observed'
    fi
    if sysctl -b debug.x1e_wifi_stats >/dev/null 2>&1; then
        echo 'x1e_wifi_stats=readable'
    else
        echo 'x1e_wifi_stats=not_observed'
    fi
}

{
    printf 'format=thena-wifi-v1\nrevision=%s\ncaptured_utc=%s\ntrigger=%s\n' "$revision" "$when" "$trigger"
    if [ "$trigger" = login ]; then
        printf 'shortcut=%s\n' "$(shortcut)"
    fi
    boot
    drivers
    ports
    services
    echo 'result=complete'
} >"$tmp"
[ ! -e "$dest" ] && [ ! -L "$dest" ] || fail 'Log name collision.'
mv -n "$tmp" "$dest"
[ ! -e "$tmp" ] || fail 'Log was not published.'
trap - EXIT
if [ "$trigger" = manual ]; then
    printf 'Saved ~/Thena-WiFi-Logs/%s\n' "${dest##*/}"
fi
