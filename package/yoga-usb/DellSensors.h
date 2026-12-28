// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// Read only. No PEP, EC, SPMI, reset, mask or trip point programming.
// The guard is for a bounded bring-up session; it does not replace cooling.
namespace Thena {
constexpr unsigned banks = 4;
constexpr uint32_t tmBase(unsigned i) { return 0x0c271000 + 0x1000*i; }
constexpr uint32_t srotBase(unsigned i) { return 0x0c222000 + 0x1000*i; }
constexpr unsigned limitDC = 650; // deliberately conservative test cutoff, not a Dell trip point

struct Thermal {
    unsigned version[banks], ctrl[banks], valid[banks], maxDC[banks], ready;
    unsigned high, fault, rejected;
    static int decode(uint32_t status) {
        int v = int(status & 0xfff);
        return (v & 0x800) ? v - 0x1000 : v;
    }
    static unsigned need(unsigned i) {
        // X1E: both sensors of every CPU plus the cluster pair, and GPU0..7.
        return i < 3 ? 0x7feu : 0x1fe0u;
    }
    bool complete() const {
        if (fault || rejected || ready != 15u || !high) return false;
        for (unsigned i=0; i<banks; ++i)
            if ((valid[i] & need(i)) != need(i)) return false;
        return true;
    }
    bool safe() const { return complete() && high < limitDC; }

    template<class Io> void sample(Io &io) {
        *this = {};
        for (unsigned i=0; i<banks; ++i) {
            uint32_t trdy = 0;
            if (!io.read(srotBase(i), 0, version[i]) || !io.read(srotBase(i), 4, ctrl[i]) ||
                !io.read(tmBase(i), 0xe4, trdy)) { fault |= 1u<<i; continue; }
            if ((version[i] >> 28) != 2 || (ctrl[i]&3) != 1 || !(trdy & 1)) continue;
            if (!(ctrl[i] & (1u<<21))) { rejected |= 1u<<i; continue; } // require temperature format
            ready |= 1u<<i;
            for (unsigned s=0; s<16; ++s) {
                if (!(ctrl[i] & (8u<<s))) continue;
                uint32_t raw = 0;
                if (!io.read(tmBase(i), 0xa0+4*s, raw)) { fault |= 1u<<i; break; }
                if (!(raw & (1u<<21))) continue;
                int dc = decode(raw);
                // Room-temperature bench only. A negative, zero or extreme
                // sample is never silently substituted or treated as cool.
                if (dc < 50 || dc > 1500) { rejected |= 1u<<i; continue; }
                valid[i] |= 1u<<s;
                if (unsigned(dc) > maxDC[i]) maxDC[i] = unsigned(dc);
            }
            if (maxDC[i] > high) high = maxDC[i];
        }
    }
};
} // namespace Thena
