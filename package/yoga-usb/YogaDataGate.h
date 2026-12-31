// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// One boot, one producer, one publisher. No lock held across USB or IOSleep.
struct YogaDataGate {
    enum State : unsigned { WAITING, READY_PERSISTENT, READY_VOLATILE, FAILED, TIMED_OUT };
    unsigned state, roots;
    static constexpr uint64_t limitUs = 600000000;

    static bool ready(State s) { return s==READY_PERSISTENT || s==READY_VOLATILE; }
    static const char *name(State s) {
        switch (s) {
        case READY_PERSISTENT: return "persistent";
        case READY_VOLATILE: return "volatile";
        case TIMED_OUT: return "timeout";
        case FAILED: return "failed";
        default: return "waiting";
        }
    }
    State poll(uint64_t origin,uint64_t now,State desired=WAITING) {
        if (now<origin || now-origin>=limitUs) desired=TIMED_OUT;
        unsigned seen=WAITING;
        if (desired==WAITING) return State(__atomic_load_n(&state,__ATOMIC_ACQUIRE));
        if (__atomic_compare_exchange_n(&state,&seen,unsigned(desired),false,
                                        __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return desired;
        return State(seen);
    }
    State finish(uint64_t origin,uint64_t now,bool started,bool lba,bool id,unsigned observed,bool store=false) {
        State next=FAILED;
        const unsigned expected=store ? ((lba && id) ? 4u : 0xffu) : ((lba==id) ? (lba ? 2u : 1u) : 0xffu);
        if (started && observed==expected)
            next=(lba || store) ? READY_PERSISTENT : READY_VOLATILE;
        return poll(origin,now,next);
    }
    void published() { __atomic_store_n(&roots,1u,__ATOMIC_RELEASE); }
    bool complete() const { return __atomic_load_n(&roots,__ATOMIC_ACQUIRE)!=0; }
};
