// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// Read-only TSENS v2 50-point monitor. Active SoC Tj thermal feed runs on an
// isolated QUP0 SE5 worker (DellEc.h). The guard provides a bounded backstop:
// 80.0 C sustained (3 desktop checks = 600 ms, or immediate pre-desktop) and
// 85.0 C immediate, above Dell TZ98._AC0 (65.85 C) and well below X1E _PSV/_CRT.
namespace Thena {
constexpr unsigned banks = 4;
constexpr uint32_t tmBase(unsigned i) { return 0x0c271000 + 0x1000*i; }
constexpr uint32_t srotBase(unsigned i) { return 0x0c222000 + 0x1000*i; }
constexpr unsigned limitDC = 800;
constexpr unsigned emergencyDC = 850;

struct Thermal {
    unsigned version[banks], ctrl[banks], valid[banks], maxDC[banks], trdy, ready;
    static constexpr unsigned maxRounds=3, windowUs=5000;
    unsigned high, fault, rejected, rounds, reads, peakPoint;
    unsigned quickReads, quickFixed;
    bool immediate;
    unsigned holes[maxRounds][banks];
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
    bool retryable() const { return rounds && rounds<maxRounds && !fault && !rejected && ready != 15u && high < limitDC; }

    // Only within a single timed acquisition. Never borrow a valid bit
    // or a temperature from an earlier guard or a previous boot.
    template<class Io> void sample(Io &io, bool rapid=false) {
        *this = {};
        immediate=rapid;
        readMissing(io);
    }
    template<class Io> void retry(Io &io) {
        if (retryable()) readMissing(io);
    }

private:
    template<class Io> void readMissing(Io &io) {
        for (unsigned i=0; i<banks; ++i) {
            const unsigned bit=1u<<i;
            uint32_t v=0, c=0, global=0;
            // Recheck the configuration of every bank even on a retry.
            if (!io.read(srotBase(i), 0, v) || !io.read(srotBase(i), 4, c) ||
                !io.read(tmBase(i), 0xe4, global)) { fault |= bit; continue; }
            if (rounds && (v!=version[i] || c!=ctrl[i])) { rejected |= bit; continue; }
            version[i]=v;
            ctrl[i]=c;
            trdy=(trdy & ~bit) | ((global & 1u)<<i);
            if ((v>>28)!=2 || (c&3)!=1 || !(c & (1u<<21)) || enabled(i)!=need(i)) {
                rejected |= bit;
                continue;
            }
            const unsigned pending=missing(i);
            for (unsigned s=0; s<16; ++s) {
                if (!(pending & (1u<<s))) continue;
                uint32_t raw = 0;
                ++reads;
                if (!io.read(tmBase(i), 0xa0+4*s, raw)) { fault |= bit; break; }
                // Desktop monitoring only. If the converter is updating, try
                // the same word up to twice more before a scheduled retry.
                // Never accept a stable code without VALID. A fault, a valid
                // high reading or an out-of-range code cannot be retried away.
                constexpr uint32_t validBit=1u<<21;
                if (immediate && !(raw & validBit)) {
                    for (unsigned k=0; k<2; ++k) {
                        ++reads;
                        ++quickReads;
                        if (!io.read(tmBase(i),0xa0+4*s,raw)) { fault |= bit; break; }
                        if (raw & validBit) { ++quickFixed; break; }
                    }
                    if (fault & bit) break;
                }
                // VALID and temperature must come from the same word.
                if (!(raw & validBit)) continue;
                int dc = decode(raw);
                if (dc < 50 || dc > 1500) { rejected |= bit; continue; }
                valid[i] |= 1u<<s;
                if (unsigned(dc) > maxDC[i]) maxDC[i] = unsigned(dc);
                if (unsigned(dc)>high) {high=unsigned(dc); peakPoint=16*i+s;}
            }
            if (!missing(i)) ready |= bit;
        }
        for (unsigned i=0; i<banks; ++i) holes[rounds][i]=missing(i);
        ++rounds;
    }
};
} // namespace Thena
