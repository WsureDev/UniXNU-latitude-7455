// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// One boot, one producer, one publisher. No lock held across USB or IOSleep.
struct YogaDataGate {
    enum State : unsigned { WAITING, READY_PERSISTENT, READY_VOLATILE, FAILED };
    unsigned state, roots;

    static bool ready(State s) { return s==READY_PERSISTENT || s==READY_VOLATILE; }
    static const char *name(State s) {
        switch (s) {
        case READY_PERSISTENT: return "persistent";
        case READY_VOLATILE: return "volatile";
        case FAILED: return "failed";
        default: return "waiting";
        }
    }
    // Storage completion is an event. Slow replay and a clock adjustment
    // cannot turn a successful open into failure or interrupt device I/O.
    State poll() const { return State(__atomic_load_n(&state, __ATOMIC_ACQUIRE)); }
    State finish(bool started,bool lba,bool id,unsigned observed,bool store=false) {
        State next=FAILED;
        const unsigned expected=store ? 4u : (lba ? 2u : 1u);
        if (started && lba==id && (!store || lba) && observed==expected)
            next=(lba || store) ? READY_PERSISTENT : READY_VOLATILE;
        unsigned seen=WAITING;
        if (__atomic_compare_exchange_n(&state,&seen,unsigned(next),false,
                                        __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return next;
        return State(seen);
    }
    void published() { __atomic_store_n(&roots,1u,__ATOMIC_RELEASE); }
    bool complete() const { return __atomic_load_n(&roots,__ATOMIC_ACQUIRE)!=0; }
};
