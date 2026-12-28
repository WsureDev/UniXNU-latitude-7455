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
    unsigned version[banks], ctrl[banks], valid[banks], maxDC[banks], trdy, ready;
    unsigned high, fault, rejected;
    static int decode(uint32_t status) {
        int v = int(status & 0xfff);
        return (v & 0x800) ? v - 0x1000 : v;
    }
    static unsigned need(unsigned i) {
        // All 50 Hamoa zones. The Dell's four SROT masks in snapshot 388
        // match these IDs, including every CPU pair, cluster and GPU.
        return i == 0 ? 0x1fffu : (i == 3 ? 0x7fffu : 0x7ffu);
    }
    unsigned enabled(unsigned i) const { return (ctrl[i]>>3)&0xffffu; }
    unsigned missing(unsigned i) const { return need(i)&~valid[i]; }
    bool complete() const { return !fault && !rejected && ready == 15u && high; }
    bool safe() const { return complete() && high < limitDC; }
    bool retryable() const { return !fault && !rejected && ready != 15u && high < limitDC; }

    template<class Io> void sample(Io &io) {
        *this = {}; // Never join partial scans or reuse a stale temperature.
        for (unsigned i=0; i<banks; ++i) {
            const unsigned bit=1u<<i;
            uint32_t global = 0;
            if (!io.read(srotBase(i), 0, version[i]) || !io.read(srotBase(i), 4, ctrl[i]) ||
                !io.read(tmBase(i), 0xe4, global)) { fault |= bit; continue; }
            // TSENS v2: TRDY is diagnostic. VALID and LAST_TEMP come from
            // one and the same Sn_STATUS read (Linux tsens-v2.c, tsens.c).
            if (global & 1) trdy |= bit;
            if ((version[i] >> 28) != 2 || (ctrl[i]&3) != 1 ||
                !(ctrl[i] & (1u<<21)) || enabled(i)!=need(i)) {
                rejected |= bit;
                continue;
            }
            for (unsigned s=0; s<16; ++s) {
                if (!(enabled(i) & (1u<<s))) continue;
                uint32_t raw = 0;
                if (!io.read(tmBase(i), 0xa0+4*s, raw)) { fault |= bit; break; }
                if (!(raw & (1u<<21))) continue;
                int dc = decode(raw);
                // Room-temperature bench only. A negative, zero or extreme
                // sample is never silently substituted or treated as cool.
                if (dc < 50 || dc > 1500) { rejected |= bit; continue; }
                valid[i] |= 1u<<s;
                if (unsigned(dc) > maxDC[i]) maxDC[i] = unsigned(dc);
            }
            if (!missing(i)) ready |= bit;
            if (maxDC[i] > high) high = maxDC[i];
        }
    }
};
} // namespace Thena
