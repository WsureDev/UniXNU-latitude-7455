// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// Latitude 7455, QUP0 SE0 only. Identifiers and report boundaries below are
// for this QTEC + ELAN pair, measured via HidP caps, not generic PTP rules.
namespace Thena {
enum Port : unsigned { Keys, Pad, Ports };
// Numeric boot diagnostics for the fixed internal HID driver.
enum HidStage : unsigned {
    Waiting, Launch, Family, EventDriver, Resource, MetaClass, Attaching,
    Running, LostInput, NoWorker
};
// wMaxInputLength from the same HID-over-I2C descriptors, length included.
constexpr unsigned inputBytes(Port p) { return p==Keys ? 11u : 31u; }
constexpr unsigned inputMax = inputBytes(Pad);
static_assert(inputMax >= inputBytes(Keys) && inputMax >= 30, "input and HID descriptor transport");
// Snapshot 401 on this unit. Never derive a buffer size from the bus.
constexpr unsigned reportBytes(Port p) { return p==Keys ? 96u : 676u; }
constexpr unsigned reportMax = reportBytes(Pad);
constexpr uint8_t address(Port p) { return p == Keys ? 5 : 0x2c; }
// DELL04F3 Col03 Input Mode (HidP feature 0x03, 16-bit). Microsoft
// Precision Touchpad Configuration Collection specifies mode 3 for PTP.
constexpr uint8_t modeReportId = 3, precisionMode = 3;
constexpr unsigned keyboardBytes = 8;
// Buttons, signed 16-bit X/Y and signed 8-bit Wheel/AC Pan.
constexpr unsigned pointerBytes = 1 + 2 * sizeof(int16_t) + 2;
constexpr unsigned outputBytes(unsigned port) { return port == Keys ? keyboardBytes : pointerBytes; }

inline unsigned get16(const uint8_t *b) { return unsigned(b[0]) | (unsigned(b[1]) << 8); }

struct Endpoint {
    unsigned size;
    unsigned command;
    unsigned reportLen;
    unsigned reportReg;
    unsigned dataReg;
    bool accept(Port p, const uint8_t *d, unsigned len) {
        size = command = reportLen = reportReg = dataReg = 0;
        if (!d || len != 30 || get16(d) != 30 || get16(d + 2) != 0x100) return false;
        if (p != Keys && p != Pad) return false;
        if (get16(d+20) != (p == Keys ? 0x6243u : 0x04f3u) ||
            get16(d+22) != (p == Keys ? 0u : 0x32fbu)) return false;
        const unsigned n = get16(d+10), cmd = get16(d+16), r = get16(d+4);
        const unsigned reg = get16(d+6);
        if (n != inputBytes(p) || r != reportBytes(p) || reg==cmd) return false;
        for (unsigned j=0; j<2; ++j) {
            const unsigned v=j ? cmd : reg;
            if (!v || v==0xffff || v==0x20 || v==get16(d+8) ||
                v==get16(d+12) || v==get16(d+18)) return false;
        }
        reportReg = reg;
        const unsigned data = get16(d+18);
        if (data && data!=0xffff && data!=0x20 && data!=get16(d+8) && data!=get16(d+12))
            dataReg = data; // Already distinct from report and command above.
        size = n;
        command = cmd;
        reportLen = r;
        return true;
    }
};

// Confirm the input bit counts that the fixed translator depends on. Other
// reports (LEDs, vendor data, features) do not change this input layout.
// No allocation, raw descriptor logging or unbounded HID item stack.
struct ReportShape {
    unsigned id1, id84;
    bool hasInputMode;
    bool check(Port port, const uint8_t *d, unsigned n) {
        *this={};
        if (port>=Ports || !d || n!=reportBytes(port)) return false;
        struct State { unsigned id, size, count, page, minimum, maximum; } st={};
        // The single enumeration worker checks the two endpoints serially.
        // Every PUSH needs a POP, both at least one byte. Accommodate every
        // balanced descriptor of the measured size without using kernel stack.
        static State stack[reportMax/2];
        unsigned depth=0, collections=0;
        unsigned usage=0;
        bool configuration=false, modeSeen=false;
        for (unsigned pos=0; pos<n;) {
            const uint8_t item=d[pos++];
            const unsigned len=(item&3)==3 ? 4 : (item&3);
            if (item==0xfe || len>n-pos) return false;
            unsigned value=0;
            for (unsigned j=0; j<len; ++j) value|=unsigned(d[pos++])<<(j*8);
            const unsigned localUsage=usage;
            if (!(item&0x0c)) usage=0; // Main items consume all local usages.
            switch (item&0xfc) {
                case 0x04: st.page=value; break;
                case 0x08: usage=len==4 ? value : (st.page<<16)|value; break;
                case 0x14: st.minimum=value; break;
                case 0x24: st.maximum=value; break;
                case 0xa0:
                    if (!len) return false;
                    ++collections;
                    if (collections==1) configuration=value==1 && localUsage==0x000d000e;
                    break;
                case 0xc0: if (len || !collections) return false; --collections; break;
                case 0xa4: if (len || depth>=n-pos) return false; stack[depth++]=st; break;
                case 0xb4: if (len || !depth) return false; st=stack[--depth]; break;
                case 0x74: st.size=value; break;
                case 0x94: st.count=value; break;
                case 0x84:
                    if (len!=1 || !value) return false;
                    st.id=value;
                    break;
                case 0xb0: // Only the dedicated Digitizers/Input Mode Feature.
                    if (port==Pad && st.id==modeReportId) {
                        hasInputMode=!modeSeen && collections && configuration &&
                            localUsage==0x000d0052 && (value&7)==2 &&
                            st.size==16 && st.count==1 && !st.minimum && st.maximum>=precisionMode;
                        modeSeen=true;
                    }
                    break;
                case 0x80: { // Input, including constant padding
                    if (!len || !collections || !st.id || !st.size || !st.count) return false;
                    if (st.id!=1 && st.id!=0x54) break;
                    unsigned &bits=st.id==1 ? id1 : id84;
                    // Report ID and the length word precede the input bits.
                    const unsigned capacity=(inputBytes(port)-sizeof(uint16_t)-1)*8;
                    if (uint64_t(st.size)*st.count>capacity-bits) return false;
                    bits+=st.size*st.count;
                    break;
                }
            }
        }
        if (depth || collections) return false;
        return port==Keys ? id1==64 : ((id1==24 || id1==64) && id84==224);
    }
};

enum Frame : unsigned { Invalid, NoEvent, ResetDone, Keyboard, Relative, Precision };
struct Output {
    uint8_t bytes[keyboardBytes];
    unsigned count;
    // Metadata for the clickpad, never part of a HID output report.
    unsigned confidentTips;
    void move(int dx,int dy) {
        const uint16_t x=uint16_t(dx), y=uint16_t(dy);
        bytes[1]=uint8_t(x); bytes[2]=uint8_t(x>>8);
        bytes[3]=uint8_t(y); bytes[4]=uint8_t(y>>8);
    }
};
static_assert(pointerBytes<=sizeof(Output::bytes), "output report capacity");

struct Translator {
    // Windows HidP_GetValueCaps for 04f3:32fb, report 0x54. SI linear
    // unit 0x11, exponent -3 cm, i.e. 0.01 mm per physical unit.
    static constexpr int maxX=3528, maxY=2431, physicalX=11440, physicalY=7940;
    // IOHIDEventService.cpp kDefaultScrollFixedResolution, for a wheel
    // without physical units. Preserve fractions across adjacent frames.
    static constexpr int wheelPerInch=9, inch=2540;
    static_assert(physicalX * wheelPerInch <= INT8_MAX * inch &&
                  physicalY * wheelPerInch <= INT8_MAX * inch, "wheel spans whole pad");
    static_assert(maxX<=INT16_MAX && maxY<=INT16_MAX, "X/Y span whole pad");
    int x, y;
    unsigned ids;
    int64_t remX,remY;
    bool tracking;
    void invalidate() { tracking=false; remX=remY=0; }
    static uint8_t wheel(int deltaSum, int maximum, int physical, int64_t &remaining) {
        const int divisor=2 * maximum * inch; // centroid of two tips
        remaining+=int64_t(deltaSum) * physical * wheelPerInch;
        const int64_t ticks=remaining/divisor;
        remaining%=divisor;
        return uint8_t(ticks);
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
            out.count = keyboardBytes;
            return Keyboard;
        }
        if (b[0] == 0x5c && n == 14) return NoEvent; // vendor report
        if (b[0] == 1 && (n == 11 || n == 6)) {
            invalidate();
            out.bytes[0] = b[1] & 3;
            out.move(int8_t(b[2]),int8_t(b[3]));
            out.count = pointerBytes;
            return Relative;
        }
        if (b[0] != 0x54 || n != inputBytes(Pad)) return Invalid;
        // ELAN 32FB: button, count, scan time, 5 parallel 40-bit contacts.
        // Use the set of IDs, independent of the order of the five slots.
        // A lift, palm, duplicate or contact change must re-anchor both axes.
        const unsigned contacts = b[1] >> 4;
        if (contacts > 5) return Invalid;
        unsigned next=0, tips=0;
        int nx=0,ny=0;
        if (contacts) {
            for (unsigned i = 0; i < 5; ++i) {
                const uint8_t *c = b + 4 + 5*i;
                if ((c[0] & 3) != 3) continue;
                const unsigned bit=1u<<(c[0]>>4);
                if (next&bit) { tips=0; break; }
                const int cx=int(get16(c+1)), cy=int(get16(c+3));
                if (cx>maxX || cy>maxY) { invalidate(); return Invalid; }
                next|=bit; ++tips;
                nx+=cx; ny+=cy;
            }
        }
        out.bytes[0] = b[1] & 1;
        // Contact Count includes lifts. Only distinct, confident live tips
        // can turn the single switch into a secondary click.
        if (tips<=contacts) out.confidentTips=tips;
        if (tips && tips==contacts && tips<=2) {
            if (tracking && next==ids) {
                if (tips==1) out.move(nx-x,ny-y);
                else {
                    // HID Wheel is positive up, Consumer AC Pan positive right.
                    // Let macOS apply the user's scroll-direction preference.
                    out.bytes[5]=wheel(y-ny,maxY,physicalY,remY);
                    out.bytes[6]=wheel(nx-x,maxX,physicalX,remX);
                }
            } else {
                remX=remY=0;
            }
            x=nx; y=ny; ids=next; tracking=true;
        } else invalidate();
        out.count=pointerBytes; // always propagate physical button release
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
    // Raw counts, no software gain or 8-bit clipping. macOS supplies mouse
    // acceleration. X/Y remain relative, signed 16-bit little endian.
    0x05,1, 0x09,0x30, 0x09,0x31, 0x16,0,0x80, 0x26,0xff,0x7f, 0x75,16, 0x95,2, 0x81,6,
    0x09,0x38, 0x15,0x81, 0x25,0x7f, 0x75,8, 0x95,1, 0x81,6, // Wheel
    0x05,0x0c, 0x0a,0x38,0x02, 0x81,6, // Consumer AC Pan
    0xc0,0xc0
};
} // namespace Thena
