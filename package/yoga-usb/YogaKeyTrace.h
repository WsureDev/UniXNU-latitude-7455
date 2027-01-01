// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// Diagnostic metadata only. Never pass scalar values, buffer sizes, handles,
// credentials or payloads here. All decisions are made by the caller before
// observation. Nothing in the trace path can delay or reject an open.
struct YogaKeyTrace {
    struct Event {
        uint32_t pid, selector, in, out, result;
    };
    struct Totals {
        uint64_t opens, calls, userMisses, unsupported, errors, repeated;
    };
    enum Outcome { Success, MissingUserBag, Unsupported, Error };

    void opened() {
        __atomic_fetch_add(&totals.opens, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&changed, true, __ATOMIC_RELEASE);
    }

    // Report distinct failures immediately. Count consecutive identical
    // failures between existing USB snapshots instead of flooding the ring.
    // Contending callers always report directly and never wait on a logger.
    bool observe(Outcome outcome, Event e) {
        __atomic_fetch_add(&totals.calls, 1, __ATOMIC_RELAXED);
        bool report = false;
        if (outcome == MissingUserBag) {
            __atomic_fetch_add(&totals.userMisses, 1, __ATOMIC_RELAXED);
        } else if (outcome != Success) {
            uint64_t &counter = outcome == Unsupported ? totals.unsupported : totals.errors;
            __atomic_fetch_add(&counter, 1, __ATOMIC_RELAXED);
            report = true;
            if (!__atomic_exchange_n(&busy, true, __ATOMIC_ACQUIRE)) {
                if (last.pid == e.pid && last.selector == e.selector && last.in == e.in &&
                    last.out == e.out && last.result == e.result) {
                    __atomic_fetch_add(&totals.repeated, 1, __ATOMIC_RELAXED);
                    report = false;
                }
                last = e;
                __atomic_store_n(&busy, false, __ATOMIC_RELEASE);
            }
        }
        __atomic_store_n(&changed, true, __ATOMIC_RELEASE);
        return report;
    }

    // Monotonic counters sampled independently, as operations can finish
    // while the writer is taking its snapshot. A quiet interval needs no row.
    bool sample(Totals &out) {
        if (!__atomic_exchange_n(&changed, false, __ATOMIC_ACQUIRE)) return false;
        if (!__atomic_exchange_n(&busy, true, __ATOMIC_ACQUIRE)) {
            last = {}; // Zero is success and cannot match a failure.
            __atomic_store_n(&busy, false, __ATOMIC_RELEASE);
        }
        out = {
            __atomic_load_n(&totals.opens, __ATOMIC_RELAXED),
            __atomic_load_n(&totals.calls, __ATOMIC_RELAXED),
            __atomic_load_n(&totals.userMisses, __ATOMIC_RELAXED),
            __atomic_load_n(&totals.unsupported, __ATOMIC_RELAXED),
            __atomic_load_n(&totals.errors, __ATOMIC_RELAXED),
            __atomic_load_n(&totals.repeated, __ATOMIC_RELAXED),
        };
        return true;
    }

private:
    Totals totals = {};
    Event last = {};
    bool busy = false;
    bool changed = false;
};

extern YogaKeyTrace yogaKeyTrace;
