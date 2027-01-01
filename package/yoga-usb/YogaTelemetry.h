// SPDX-License-Identifier: MIT
#pragma once

// X1E's 19.2 MHz reference clock advances 96 ticks in 5 microseconds.
// AMU counter 0 counts core cycles and counter 1 counts active reference ticks.
// The timer interrupt only records deltas. All divisions run on the sampler.
struct YogaAmuTotals {
    uint64_t cycles=0, reference=0, coreUs=0, intervals=0, flatUs=0, gaps=0;
};

struct YogaCoreSample {
    // Preserve the existing timer-hook read cadence (one AMU pair per 50 ms
    // at most per core). Long intervals still contribute in full.
    static constexpr uint64_t readIntervalUs=50000;
    uint64_t previous=0, cycles=0, reference=0;
    bool seeded=false;
    uint64_t version=0;
    YogaAmuTotals totals;

    // Single IRQ writer per MPIDR. The sampler never modifies these totals.
    static void add(uint64_t &counter,uint64_t delta) {
        __atomic_store_n(&counter,__atomic_load_n(&counter,__ATOMIC_RELAXED)+delta,__ATOMIC_SEQ_CST);
    }
    void update(uint64_t us,uint64_t core,uint64_t constant) {
        if (seeded) {
            const uint64_t v=__atomic_load_n(&version,__ATOMIC_RELAXED);
            __atomic_store_n(&version,v+1,__ATOMIC_SEQ_CST);
            if (us<=previous || core<cycles || constant<reference ||
                ((core==cycles)!=(constant==reference))) {
                // A reset, backwards clock or one stopped counter gives no
                // usable ratio. Rebase here and expose the gap in the log.
                add(totals.gaps,1);
            } else {
                const uint64_t elapsed=us-previous;
                add(totals.intervals,1);
                add(totals.coreUs,elapsed);
                if (constant==reference) {
                    // Idle and frozen counters are indistinguishable. Record
                    // their coverage explicitly without inventing a frequency.
                    add(totals.flatUs,elapsed);
                } else {
                    add(totals.cycles,core-cycles);
                    add(totals.reference,constant-reference);
                }
            }
            __atomic_store_n(&version,v+2,__ATOMIC_SEQ_CST);
        }
        previous=us;
        cycles=core;
        reference=constant;
        seeded=true;
    }

    // A concurrent update defers this core to the next report. Retain the
    // old cursor so no interval is lost and no reader spins against an IRQ.
    bool read(YogaAmuTotals &cursor,YogaAmuTotals &delta) const {
        const uint64_t v=__atomic_load_n(&version,__ATOMIC_SEQ_CST);
        if (v&1) return false;
        YogaAmuTotals next;
        next.cycles=__atomic_load_n(&totals.cycles,__ATOMIC_SEQ_CST);
        next.reference=__atomic_load_n(&totals.reference,__ATOMIC_SEQ_CST);
        next.coreUs=__atomic_load_n(&totals.coreUs,__ATOMIC_SEQ_CST);
        next.intervals=__atomic_load_n(&totals.intervals,__ATOMIC_SEQ_CST);
        next.flatUs=__atomic_load_n(&totals.flatUs,__ATOMIC_SEQ_CST);
        next.gaps=__atomic_load_n(&totals.gaps,__ATOMIC_SEQ_CST);
        if (v!=__atomic_load_n(&version,__ATOMIC_SEQ_CST)) return false;
        delta={next.cycles-cursor.cycles,next.reference-cursor.reference,next.coreUs-cursor.coreUs,
               next.intervals-cursor.intervals,next.flatUs-cursor.flatUs,next.gaps-cursor.gaps};
        cursor=next;
        return true;
    }
};

struct YogaAmuCluster {
    YogaAmuTotals sum;
    unsigned cores=0, deferred=0;
    uint64_t maxActiveMHz=0;
    bool overflow=false;

    // Averages use sums of raw counts, weighted by the observed time on
    // each core. Keep raw counts and flag arithmetic overflow explicitly.
    uint64_t ratio(uint64_t value,uint64_t scale,uint64_t divisor,uint64_t units) {
        if (!divisor) return 0;
        uint64_t n,d;
        if (__builtin_mul_overflow(value,scale,&n) || __builtin_mul_overflow(divisor,units,&d)) {
            overflow=true;
            return 0;
        }
        return n/d + (n%d >= d/2+d%2);
    }
    void add(uint64_t &field,uint64_t delta) {
        if (__builtin_add_overflow(field,delta,&field)) overflow=true;
    }
    void collect(const YogaCoreSample &sample,YogaAmuTotals &cursor) {
        YogaAmuTotals d;
        if (!sample.read(cursor,d)) { ++deferred; return; }
        if (d.reference) {
            ++cores;
            const uint64_t mhz=ratio(d.cycles,96,d.reference,5);
            if (mhz>maxActiveMHz) maxActiveMHz=mhz;
        }
        add(sum.cycles,d.cycles);
        add(sum.reference,d.reference);
        add(sum.coreUs,d.coreUs);
        add(sum.intervals,d.intervals);
        add(sum.flatUs,d.flatUs);
        add(sum.gaps,d.gaps);
    }
    // AMU activity fraction can include kernel and firmware execution.
    // Expose counter skew, including >100%, instead of clipping the sample.
    uint64_t dutyPct() { return ratio(sum.reference,100*5,sum.coreUs,96); }
    uint64_t activeMHz() { return ratio(sum.cycles,96,sum.reference,5); }
    uint64_t effectiveMHz() { return ratio(sum.cycles,1,sum.coreUs,1); }
};

inline bool yogaTemperature(uint32_t raw, int &deciC) {
    if (!(raw & (1u << 21))) return false;
    deciC = static_cast<int>((raw & 4095) ^ 2048) - 2048;
    return deciC >= -400 && deciC <= 1500;
}
