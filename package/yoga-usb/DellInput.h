// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// Latitude 7455, QUP0 SE0 only. Identifiers and report boundaries below are
// for this QTEC + ELAN pair, measured via HidP caps, not generic PTP rules.
namespace Thena {
enum Port : unsigned { Keys, Pad, Ports };
constexpr unsigned inputMax = 64;
constexpr uint8_t address(Port p) { return p == Keys ? 5 : 0x2c; }

inline unsigned get16(const uint8_t *b) { return unsigned(b[0]) | (unsigned(b[1]) << 8); }

struct Endpoint {
    unsigned size;
    unsigned command;
    unsigned reportLen;
    bool accept(Port p, const uint8_t *d, unsigned len) {
        size = command = reportLen = 0;
        if (!d || len != 30 || get16(d) != 30 || get16(d + 2) != 0x100) return false;
        if (p != Keys && p != Pad) return false;
        if (get16(d+20) != (p == Keys ? 0x6243u : 0x04f3u) ||
            get16(d+22) != (p == Keys ? 0u : 0x32fbu)) return false;
        const unsigned n = get16(d+10), cmd = get16(d+16), r = get16(d+4);
        if (n > inputMax || n < (p == Keys ? 11u : 31u) || !cmd || cmd == 0xffff ||
            !r || r > 4096 || !get16(d+6) || cmd == 0x20 || cmd == get16(d+6) ||
            cmd == get16(d+8) || cmd == get16(d+12) || cmd == get16(d+18)) return false;
        size = n;
        command = cmd;
        reportLen = r;
        return true;
    }
};

enum Frame : unsigned { Invalid, NoEvent, ResetDone, Keyboard, Relative, Precision };
struct Output {
    uint8_t bytes[8];
    unsigned count;
};

struct Translator {
    // Only the current contact is needed to make relative pointer events.
    int x, y;
    unsigned id;
    bool tracking;
    void invalidate() { tracking = false; }

    static uint8_t relative(int delta) {
        return static_cast<uint8_t>(delta < -127 ? -127 : (delta > 127 ? 127 : delta));
    }
    Frame convert(Port port, const uint8_t *packet, unsigned available, Output &out) {
        out = {};
        if (!packet || available < 2 || available > inputMax || port >= Ports) return Invalid;
        const unsigned n = get16(packet); // includes both length bytes
        if (n == 0) { invalidate(); return ResetDone; }
        if (n == 0xffff) return NoEvent;
        if (n < 3 || n > available) return Invalid;
        const uint8_t *b = packet + 2;
        if (port == Keys) {
            if (b[0] == 2 && n == 5) return NoEvent;  // leave media controls out of this keyboard
            if (b[0] != 1 || n != 11) return Invalid;
            out.bytes[0] = b[1]; // modifiers
            for (unsigned i = 2; i < 8; ++i) {
                const uint8_t usage = b[i + 1];
                if (usage > 0x9a) return Invalid;
                out.bytes[i] = usage;
            }
            out.count = 8;
            return Keyboard;
        }
        if (b[0] == 0x5c && n == 14) return NoEvent; // vendor report
        if (b[0] == 1 && (n == 11 || n == 6)) {
            invalidate();
            out.bytes[0] = b[1] & 3;
            out.bytes[1] = b[2] == 0x80 ? 0x81 : b[2];
            out.bytes[2] = b[3] == 0x80 ? 0x81 : b[3];
            out.count = 3;
            return Relative;
        }
        if (b[0] != 0x54 || n != 31) return Invalid;
        // ELAN 32FB: button, count, scan time, 5 parallel 40-bit contacts.
        // Track only one confident tip. Re-anchor after lift, palm, multiple
        // fingers or a changed contact id so the cursor cannot jump.
        const unsigned contacts = b[1] >> 4;
        if (contacts > 5) return Invalid;
        const uint8_t *tip = nullptr;
        if (contacts == 1) {
            for (unsigned i = 0; i < 5; ++i) {
                const uint8_t *c = b + 4 + 5*i;
                if ((c[0] & 3) != 3) continue;
                if (tip) { tip = nullptr; break; }
                tip = c;
            }
        }
        out.bytes[0] = b[1] & 1;
        if (tip) {
            const int nx = int(get16(tip+1)), ny = int(get16(tip+3));
            if (nx > 3528 || ny > 2431) { invalidate(); return Invalid; }
            const unsigned nextID = tip[0] >> 4;
            if (tracking && nextID == id) {
                out.bytes[1] = relative(nx - x);
                out.bytes[2] = relative(ny - y);
            }
            x = nx; y = ny; id = nextID; tracking = true;
        } else invalidate();
        out.count = 3; // always propagate physical button release
        return Precision;
    }
};

// Two standard, independent, single-report services. No Apple vendor IDs,
// unimplemented feature reports, or output commands on the physical bus.
constexpr uint8_t keyboardDescriptor[] = {
    0x05,1, 0x09,6, 0xa1,1, 0x05,7, 0x19,0xe0, 0x29,0xe7,
    0x15,0, 0x25,1, 0x75,1, 0x95,8, 0x81,2, 0x75,8, 0x95,1, 0x81,1,
    0x19,0, 0x29,0x9a, 0x15,0, 0x26,0x9a,0, 0x75,8, 0x95,6, 0x81,0, 0xc0
};
constexpr uint8_t pointerDescriptor[] = {
    0x05,1, 0x09,2, 0xa1,1, 0x09,1, 0xa1,0, 0x05,9, 0x19,1, 0x29,2,
    0x15,0, 0x25,1, 0x95,2, 0x75,1, 0x81,2, 0x95,1, 0x75,6, 0x81,1,
    0x05,1, 0x09,0x30, 0x09,0x31, 0x15,0x81, 0x25,0x7f, 0x75,8, 0x95,2,
    0x81,6, 0xc0,0xc0
};
} // namespace Thena
