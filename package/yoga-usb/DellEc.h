// SPDX-License-Identifier: MIT
#pragma once
#include "DellGeni.h"

namespace Thena {
// Experimental/Unconfirmed selector 0. RX is three opaque bytes, not verified FAN1 RPM.
// SE5 is separate from the SE0 HID engine. No GPIO, vote, timing, IRQ-enable,
// watermark, DMA, reset, packing or fan-control writes. Never scan other targets.
constexpr uint32_t ecEngine=0x00b94000;
enum class EcResult { Sample, Invalid, Blocked, Occupied, Fatal };

struct EcReport {
    unsigned ok, err, streak, busy, raw, broken, received;
    uint64_t stamp;
    void record(EcResult result,unsigned bytes,uint64_t now) {
        raw=received=0;
        if (result==EcResult::Occupied) {
            if (++busy>=3) broken=1;
            return;
        }
        busy=0;
        if (result==EcResult::Sample) {
            ++ok; streak=0; raw=bytes; stamp=now; received=1;
        } else if (result==EcResult::Invalid) {
            ++err;
            if (++streak>=3) broken=1;
        } else if (result==EcResult::Fatal || result==EcResult::Blocked) {
            ++err; broken=1;
        }
    }
    bool fresh(uint64_t now) const { return received && now>=stamp && now-stamp<=2000000; }
};

// Single writer. Readers never wait for the worker, even on emergency shutdown.
struct EcSnapshot {
    unsigned version, ok, err, raw, broken, received;
    uint64_t stamp;
    void publish(const EcReport &v) {
        __atomic_add_fetch(&version,1u,__ATOMIC_SEQ_CST);
        __atomic_store_n(&ok,v.ok,__ATOMIC_SEQ_CST);
        __atomic_store_n(&err,v.err,__ATOMIC_SEQ_CST);
        __atomic_store_n(&raw,v.raw,__ATOMIC_SEQ_CST);
        __atomic_store_n(&stamp,v.stamp,__ATOMIC_SEQ_CST);
        __atomic_store_n(&received,v.received,__ATOMIC_SEQ_CST);
        __atomic_store_n(&broken,v.broken,__ATOMIC_SEQ_CST);
        __atomic_add_fetch(&version,1u,__ATOMIC_SEQ_CST);
    }
    bool copy(EcReport &v) const {
        unsigned n=__atomic_load_n(&version,__ATOMIC_SEQ_CST);
        if (n&1u) return false;
        v.ok=__atomic_load_n(&ok,__ATOMIC_SEQ_CST);
        v.err=__atomic_load_n(&err,__ATOMIC_SEQ_CST);
        v.raw=__atomic_load_n(&raw,__ATOMIC_SEQ_CST);
        v.stamp=__atomic_load_n(&stamp,__ATOMIC_SEQ_CST);
        v.received=__atomic_load_n(&received,__ATOMIC_SEQ_CST);
        v.broken=__atomic_load_n(&broken,__ATOMIC_SEQ_CST);
        return n==__atomic_load_n(&version,__ATOMIC_SEQ_CST);
    }
};

template<class Io> struct EcBus {
    Io *io;
    const char *reason;
    bool mapped, opened, armed;
    unsigned state, txDepth, rxDepth, wrapper, issued, lastIrq, controls;
    static constexpr unsigned errors=0x33007e3eu, active=1u, secondary=1u<<12;
    // Only acknowledge observed master events. Never clear secondary IRQs or reserved bits.
    static constexpr unsigned clearable=errors|0x4c2000c1u;
    static constexpr unsigned cancelCmd=4u, abortCmd=2u;
    unsigned mux[2], vote, s5, parent, proto, clk, scl, irq, mask, gran, tx0,tx1,rx0,rx1,width;
    static constexpr unsigned nack=1u<<10, done=1u, failure=8u, addr=0x3bu<<9;
    EcResult stop(const char *why,EcResult kind=EcResult::Fatal) { reason=why; return kind; }
    bool rd(unsigned reg,unsigned &v) { return io->read(ecEngine,reg,v); }
    bool idle(bool &free) {
        unsigned tx,rx;
        if (!rd(0x40,state) || !rd(0x800,tx) || !rd(0x804,rx)) return false;
        free=!(state&0x1001u) && !(tx&0xfffffff) && !(rx&0x1ffffff);
        return true;
    }
    static bool timing(unsigned clock,unsigned counters) {
        if (!(clock&1) || (clock&~0xfff1u) || (counters&0xc0000000u)) return false;
        const unsigned div=clock>>4, cycle=counters&1023, hi=counters>>20, lo=(counters>>10)&1023;
        if (!div || hi<3 || lo<5 || cycle<16 || hi+lo+2>cycle ||
            div*cycle<174 || div*cycle>214) return false;
        // Frequency alone cannot constrain the duty cycle. Admit the DSDT
        // tuple, the Linux 19.2 MHz tuple and the two 24-cycle candidates.
        return (div==7 && cycle==26 && hi==10 && (lo==11 || lo==12)) ||
               (div==8 && cycle==24 && hi==7 && (lo==10 || lo==12));
    }
    EcResult open(Io &access) {
        armed=false;
        issued=lastIrq=controls=0;
        io=&access;
        if (!mapped) {
            if (!io->add(pin(20)) || !io->add(pin(21)) || !io->add(votes,false) ||
                !io->add(ahb) || !io->add(functional)) return stop("map");
            mapped=true;
        }
        if (!io->read(pin(20),0,mux[0]) || !io->read(pin(21),0,mux[1])) return stop("mmio");
        if ((mux[0]&60)!=4 || (mux[1]&60)!=4) return stop("pins",EcResult::Blocked);
        unsigned m,s,c,x;
        if (!io->read(votes,0x20,vote) || !io->read(ahb,0,m) || !io->read(ahb,4,s) ||
            !io->read(ahb,8,c) || !io->read(ahb,0x18,x) || !io->read(functional,0x62c,s5) ||
            !io->read(functional,0x63c,parent)) return stop("mmio");
        if (vote==~0u || (vote&0x83c0)!=0x83c0 || ((m|s|c|x|s5)&0x80000000u) ||
            (parent&0x371e)) return stop("clock",EcResult::Blocked);
        // No access to the gated SE address space before the branch checks above.
        if (!opened && !io->add(ecEngine,true)) return stop("map");
        opened=true;
        unsigned disabled,sel,dma;
        if (!rd(0x68,proto) || !rd(0x64,disabled) || !rd(0x7c,sel) || !rd(0x258,dma)) return stop("mmio");
        if (((proto>>8)&255)!=3 || (disabled&1) || (sel&7) || (dma&1))
            return stop("protocol",EcResult::Blocked);
        bool free;
        if (!idle(free)) return stop("mmio");
        if (!free) return stop("busy",EcResult::Occupied);
        unsigned tx,rx;
        if (!rd(0xe24,tx) || !rd(0xe28,rx) || !rd(0x48,clk) || !rd(0x278,scl)) return stop("mmio");
        // GENI >=3.10 has an eight-bit depth field. Do not alias a deep
        // FIFO to a small one by assuming bit 23 is an unrelated flag.
        txDepth=(tx>>16)&255; rxDepth=(rx>>16)&255;
        if (!rd(0x610,irq) || !rd(0x614,mask) || !rd(0xe1c,wrapper)) return stop("mmio");
        if (txDepth<16 || txDepth>64 || rxDepth<16 || rxDepth>64) return stop("depth",EcResult::Blocked);
        if (!timing(clk,scl)) return stop("timing",EcResult::Blocked);
        if (irq) return stop("irq",EcResult::Blocked);
        if (!rd(0x254,gran) || !rd(0x260,tx0) || !rd(0x264,tx1) ||
            !rd(0x284,rx0) || !rd(0x288,rx1)) return stop("mmio");
        width=0;
        if (!gran && tx0==rx0 && tx1==rx1) {
            if (tx0==0x7f8fe && tx1==0xffefe) width=4;
            if (tx0==0xff && !tx1) width=1; // one MSB-first 8-bit vector with STOP
        }
        if (!width) return stop("fifo",EcResult::Blocked);
        armed=true;
        return stop("ready",EcResult::Sample);
    }

    bool ack(unsigned observed) {
        const unsigned bits=observed&clearable;
        return !bits || io->write(ecEngine,0x618,bits);
    }
    bool ownerActive(bool &running) {
        unsigned command;
        if (!rd(0x40,state)) return false;
        running=(state&active)!=0;
        // Bit 12 reports the SECONDARY sequencer, not SCL. Never send
        // master controls based on that bit or an unconfirmed command.
        return !running || (issued && rd(0x600,command) && command==issued);
    }
    bool waitInactive(unsigned limit) {
        for (unsigned n=0;n<limit;++n) {
            if (!rd(0x40,state)) return false;
            if (!(state&active)) return true;
            io->delay(10);
        }
        return false;
    }
    bool finish() {
        // Require both sequencers and both FIFOs idle after the final command.
        for (unsigned i=0;i<32;++i) {
            bool free;
            unsigned pending;
            if (!idle(free) || !rd(0x610,pending)) return false;
            if (free && !pending) return true;
            if (pending&errors) { lastIrq|=pending; return false; }
            io->delay(10);
        }
        return false;
    }
    bool recover() {
        if (!issued) return false;
        unsigned pending;
        if (!rd(0x610,pending) || (pending&2u)) return false; // overrun: ownership ambiguous
        lastIrq|=pending;
        for (unsigned attempt=0;attempt<2;++attempt) {
            bool running;
            if (!ownerActive(running)) return false;
            if (!running) break;
            const unsigned op=attempt ? abortCmd : cancelCmd;
            if (!io->write(ecEngine,0x604,op)) return false;
            controls|=op;
            if (waitInactive(100)) break;
        }
        // Only discard the bounded response from our RX. No speculative
        // dequeues on TX or after a master that could not be stopped.
        if (!rd(0x40,state) || (state&active) || !rd(0x610,pending) || (pending&2u)) return false;
        lastIrq|=pending;
        if ((issued>>27)==2) {
            unsigned count;
            if (!rd(0x804,count)) return false;
            count&=0x1ffffff;
            if (count>rxDepth) return false;
            for (unsigned j=0;j<count;++j) {
                unsigned discard;
                if (!rd(0x780,discard)) return false;
            }
        }
        if (!rd(0x610,pending)) return false;
        lastIrq|=pending;
        return !(pending&2u) && ack(pending) && finish();
    }
    EcResult phase(bool read,unsigned &bytes) {
        const unsigned command=((read?2u:1u)<<27)|addr|(read?0u:4u);
        if (!io->write(ecEngine,0x600,command)) return stop("mmio");
        issued=command;
        if (!read) {
            // No dependency on TX watermark or IRQ delivery.
            const unsigned data=0x0022fb;
            for (unsigned k=0;k<3;k+=width)
                if (!io->write(ecEngine,0x700,width==4?data:((data>>(8*k))&255))) return stop("mmio");
        }
        for (unsigned n=0;n<500;++n) {
            unsigned event;
            if (!rd(0x610,event)) return stop("mmio");
            lastIrq|=event;
            if ((event&(errors&~(nack|failure))) || ((event&failure) && !(event&nack)))
                return stop("bus");
            if (event&nack) return stop("nack",EcResult::Invalid);
            if (!(event&done)) { io->delay(10); continue; }
            if (!read) {
                // STOP_STRETCH holds the combined transfer open. No full
                // idle check here and no delay for the secondary sequencer.
                unsigned tx;
                if (!ack(event) || !waitInactive(16) || !rd(0x800,tx) || (tx&0xfffffff))
                    return stop("tx");
                return EcResult::Sample;
            }
            unsigned status,used=0;
            if (!rd(0x804,status)) return stop("mmio");
            const unsigned words=status&0x1ffffff, tail=(status>>28)&7;
            if (words>3 || (width==4 && words>1)) return stop("overflow");
            for (unsigned j=0;j<words;++j) {
                unsigned word;
                if (!rd(0x780,word)) return stop("mmio");
                const unsigned take=(j+1==words && (status>>31) && tail) ? tail : width;
                if (take>width || used+take>3) return stop("length");
                for (unsigned k=0;k<take;++k) {
                    bytes=(bytes<<8)|((word>>(8*k))&255);
                    ++used;
                }
            }
            if (!ack(event)) return stop("mmio");
            if (!finish()) return stop("drain");
            if (used!=3 || (bytes&65535)==65535) return stop("reply",EcResult::Invalid);
            return EcResult::Sample;
        }
        return stop("timeout");
    }
    EcResult query(unsigned &bytes) {
        bytes=issued=lastIrq=controls=0;
        if (!armed) return stop("closed");
        armed=false;
        bool free;
        if (!idle(free) || !rd(0x610,irq)) return stop("mmio");
        if (!free) return stop("busy",EcResult::Occupied);
        if (irq) return stop("irq",EcResult::Blocked);
        // Prime both lengths before the stretched interval.
        if (!io->write(ecEngine,0x26c,3) || !io->write(ecEngine,0x270,3)) return stop("mmio");
        EcResult result=phase(false,bytes);
        if (result==EcResult::Sample) result=phase(true,bytes);
        if (result!=EcResult::Sample) {
            // The previous length registers are not ownership evidence.
            bytes=0;
            if (issued && !recover()) return stop("unclean");
            // Cancellation, abort and late protocol errors always latch off.
            if (controls || (lastIrq&(errors&~(nack|failure)))) result=EcResult::Fatal;
        }
        issued=0;
        return result;
    }
};
}
