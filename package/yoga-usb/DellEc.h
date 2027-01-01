// SPDX-License-Identifier: MIT
#pragma once
#include "DellGeni.h"
#include "DellSafety.h"

namespace Thena {
// Dell EC I2C6 on QUP0 SE5 (0x00b94000, slave 0x3b), isolated from SE0 HID.
// DSDT STMP (0x354db) writes {0xFB, 0x20, id, 0x02, lo, hi} to RB20 in 0.1 C:
// channel 0x01 (FECI) carries real TSENS SoC Tj (clamped per DellSafety.h) and
// channels 0x02..0x07 (TZ71..TZ76 active on SYNB=0x0A) carry boardTempDC().
// DSDT RFAN (0x35583) writes {0xFB, 0x22, 0x00} with repeated-start 3-byte
// read on RB22 and decodes uint16_t((rx[2] << 8) | rx[1]), 0xFFFF sentinel.
constexpr uint32_t ecEngine=0x00b94000;
enum class EcMode : unsigned { Off=0, ObserveOnly=1, Active=2 };
enum class EcResult { Sample, Invalid, Blocked, Occupied, Fatal };

struct EcReport {
    unsigned mode, ok, err, streak, stmpOk, stmpErr, stmpStreak, socDC;
    unsigned busy, raw, rpm, peak, valid, broken, received;
    unsigned rfanDisabled, stmpDisabled, auxDisabledMask;
    uint8_t auxStreak[8];
    uint64_t stamp, lastOkUs;

    static unsigned decodeFanWord(unsigned bytes) {
        return ((bytes&0xffu)<<8)|((bytes>>8)&0xffu);
    }
    void recordOpenFailure(EcResult result) {
        raw=rpm=valid=received=0;
        if (result==EcResult::Occupied) {
            if (++busy>=Safety::ecBusyCount) broken=1;
            return;
        }
        busy=0;
        ++err;
        broken=1;
    }
    void recordTemp(EcResult result,unsigned clampedDC,uint64_t now) {
        if (result==EcResult::Occupied) {
            if (++busy>=Safety::ecBusyCount) broken=1;
            return;
        }
        busy=0;
        if (result==EcResult::Sample) {
            ++stmpOk;
            stmpStreak=0;
            socDC=clampedDC;
            lastOkUs=now;
        } else if (result==EcResult::Invalid) {
            ++stmpErr;
            if (++stmpStreak>=Safety::stmpFailures) {
                stmpDisabled=1;
                if (rfanDisabled) broken=1;
            }
        } else {
            ++stmpErr;
            broken=1;
        }
    }
    void recordAuxTemp(unsigned channel,EcResult result,uint64_t now) {
        if (channel<2u || channel>7u) return;
        if (result==EcResult::Occupied) {
            if (++busy>=Safety::ecBusyCount) broken=1;
            return;
        }
        busy=0;
        if (result==EcResult::Sample) {
            auxStreak[channel]=0;
            lastOkUs=now;
        } else if (result==EcResult::Invalid) {
            if (++auxStreak[channel]>=Safety::auxFailures) auxDisabledMask|=1u<<channel;
        } else {
            ++stmpErr;
            broken=1;
        }
    }
    void record(EcResult result,unsigned bytes,uint64_t now) {
        raw=rpm=valid=received=0;
        if (result==EcResult::Occupied) {
            if (++busy>=Safety::ecBusyCount) broken=1;
            return;
        }
        busy=0;
        if (result==EcResult::Sample) {
            ++ok;
            streak=0;
            raw=bytes;
            stamp=now;
            lastOkUs=now;
            received=1;
            const unsigned word=decodeFanWord(bytes);
            if (word!=0xffffu && word<=Safety::fanMaxRpm) {
                valid=1;
                rpm=word;
                if (word>peak) peak=word;
            }
        } else if (result==EcResult::Invalid) {
            ++err;
            if (++streak>=Safety::rfanFailures) {
                rfanDisabled=1;
                if (mode!=unsigned(EcMode::Active) || stmpDisabled) broken=1;
            }
        } else if (result==EcResult::Fatal || result==EcResult::Blocked) {
            ++err;
            broken=1;
        }
    }
    bool fresh(uint64_t now) const {
        return !broken && received && now>=stamp && now-stamp<=Safety::fanFreshUs;
    }
};

// Single writer. Readers never wait for the worker, even on emergency shutdown.
struct EcSnapshot {
    unsigned version, mode, ok, err, stmpOk, stmpErr, socDC;
    unsigned raw, rpm, peak, valid, broken, received;
    uint64_t stamp, lastOkUs;
    void publish(const EcReport &v) {
        __atomic_add_fetch(&version,1u,__ATOMIC_SEQ_CST);
        __atomic_store_n(&mode,v.mode,__ATOMIC_SEQ_CST);
        __atomic_store_n(&ok,v.ok,__ATOMIC_SEQ_CST);
        __atomic_store_n(&err,v.err,__ATOMIC_SEQ_CST);
        __atomic_store_n(&stmpOk,v.stmpOk,__ATOMIC_SEQ_CST);
        __atomic_store_n(&stmpErr,v.stmpErr,__ATOMIC_SEQ_CST);
        __atomic_store_n(&socDC,v.socDC,__ATOMIC_SEQ_CST);
        __atomic_store_n(&raw,v.raw,__ATOMIC_SEQ_CST);
        __atomic_store_n(&rpm,v.rpm,__ATOMIC_SEQ_CST);
        __atomic_store_n(&peak,v.peak,__ATOMIC_SEQ_CST);
        __atomic_store_n(&valid,v.valid,__ATOMIC_SEQ_CST);
        __atomic_store_n(&stamp,v.stamp,__ATOMIC_SEQ_CST);
        __atomic_store_n(&lastOkUs,v.lastOkUs,__ATOMIC_SEQ_CST);
        __atomic_store_n(&received,v.received,__ATOMIC_SEQ_CST);
        __atomic_store_n(&broken,v.broken,__ATOMIC_SEQ_CST);
        __atomic_add_fetch(&version,1u,__ATOMIC_SEQ_CST);
    }
    bool copy(EcReport &v) const {
        unsigned n=__atomic_load_n(&version,__ATOMIC_SEQ_CST);
        if (n&1u) return false;
        v.mode=__atomic_load_n(&mode,__ATOMIC_SEQ_CST);
        v.ok=__atomic_load_n(&ok,__ATOMIC_SEQ_CST);
        v.err=__atomic_load_n(&err,__ATOMIC_SEQ_CST);
        v.stmpOk=__atomic_load_n(&stmpOk,__ATOMIC_SEQ_CST);
        v.stmpErr=__atomic_load_n(&stmpErr,__ATOMIC_SEQ_CST);
        v.socDC=__atomic_load_n(&socDC,__ATOMIC_SEQ_CST);
        v.raw=__atomic_load_n(&raw,__ATOMIC_SEQ_CST);
        v.rpm=__atomic_load_n(&rpm,__ATOMIC_SEQ_CST);
        v.peak=__atomic_load_n(&peak,__ATOMIC_SEQ_CST);
        v.valid=__atomic_load_n(&valid,__ATOMIC_SEQ_CST);
        v.stamp=__atomic_load_n(&stamp,__ATOMIC_SEQ_CST);
        v.lastOkUs=__atomic_load_n(&lastOkUs,__ATOMIC_SEQ_CST);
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
    // Include bit 31 (0x80000000) in M_IRQ_CLEAR and allow benign RX status
    // bits (M_SEC_IRQ | M_RX_FIFO_LAST | M_RX_IRQ = 0x88000080) that QUPv3
    // GENI 3.x (proto=0x303) can retain while idle after I2C master reads.
    static constexpr unsigned clearable=errors|0xcc2000c1u;
    static constexpr unsigned rxBenign=0x88000080u;
    static constexpr unsigned cancelCmd=4u, abortCmd=2u;
    unsigned mux[2], vote, added, s5, parent, proto, clk, scl, irq, mask, gran, tx0,tx1,rx0,rx1,width;
    static constexpr unsigned nack=1u<<10, done=1u, failure=8u, addr=0x3bu<<9;
    static constexpr unsigned dsdtClk=0x71u, dsdtScl=0xa02c1au;
    static constexpr unsigned stmpPrimaryChannel=0x01u, stmpAuxFirst=0x02u, stmpAuxLast=0x07u;

    static constexpr unsigned boardTempDC(unsigned socDC) {
        return Safety::boardTempDC(socDC);
    }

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
        if (!div || hi<Safety::ecMinHighTicks || lo<Safety::ecMinLowTicks ||
            cycle<Safety::minCycleTicks || hi+lo+Safety::ecOverheadTicks>cycle ||
            div*cycle<Safety::ecMinSourceTicks || div*cycle>Safety::ecMaxSourceTicks) return false;
        // Admit Dell DSDT I2C6.CLKD (7/26/10/11), Linux 19.2 MHz (7/26/10/12),
        // and the two 24-cycle 100 kHz tuples. Reject 400 kHz profiles.
        return (div==7 && cycle==26 && hi==10 && (lo==11 || lo==12)) ||
               (div==8 && cycle==24 && hi==7 && (lo==10 || lo==12));
    }
    void rearm() {
        if (opened && width) armed=true;
    }
    EcResult open(Io &access) {
        armed=false;
        issued=lastIrq=controls=0;
        io=&access;
        if (!mapped) {
            if (!io->add(pin(20)) || !io->add(pin(21)) || !io->add(votes,true) ||
                !io->add(ahb) || !io->add(functional)) return stop("map");
            mapped=true;
        }
        if (!io->read(pin(20),0,mux[0]) || !io->read(pin(21),0,mux[1])) return stop("mmio");
        if ((mux[0]&60)!=4 || (mux[1]&60)!=4) return stop("pins",EcResult::Blocked);
        if (!io->read(votes,0x20,vote) || !io->read(functional,0x63c,parent)) return stop("mmio");
        if (vote==~0u || parent==~0u || (parent&0x371eu)) return stop("clock",EcResult::Blocked);
        const unsigned missingVote=0x83c0u & ~vote;
        if (missingVote) {
            if (!io->write(votes,0x20,vote|missingVote)) return stop("mmio");
            added|=missingVote;
            io->delay(Safety::clockSettleUs);
            if (!io->read(votes,0x20,vote)) return stop("mmio");
        }
        unsigned m,s,c,x;
        if (!io->read(ahb,0,m) || !io->read(ahb,4,s) || !io->read(ahb,8,c) ||
            !io->read(ahb,0x18,x) || !io->read(functional,0x62c,s5)) return stop("mmio");
        if ((vote&0x83c0u)!=0x83c0u || ((m|s|c|x|s5)&0x80000000u))
            return stop("clock",EcResult::Blocked);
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
        // GENI >=3.10 has an eight-bit depth field.
        txDepth=(tx>>16)&255; rxDepth=(rx>>16)&255;
        if (!quietIrq(irq) || !rd(0x614,mask) || !rd(0xe1c,wrapper)) return stop("mmio");
        if (txDepth<Safety::fifoMinWords || txDepth>Safety::fifoMaxWords ||
            rxDepth<Safety::fifoMinWords || rxDepth>Safety::fifoMaxWords) return stop("depth",EcResult::Blocked);
        if (irq & ~rxBenign) return stop("irq",EcResult::Blocked);
        if (!clk && !scl) {
            if (!io->write(ecEngine,0x48,dsdtClk) || !io->write(ecEngine,0x278,dsdtScl))
                return stop("mmio");
            clk=dsdtClk; scl=dsdtScl;
        } else if (!timing(clk,scl)) {
            return stop("timing",EcResult::Blocked);
        }
        if (wrapper&4u) {
            if (!io->write(ecEngine,0xe1c,wrapper&~4u)) return stop("mmio");
            wrapper&=~4u;
        }
        if (!rd(0x254,gran) || !rd(0x260,tx0) || !rd(0x264,tx1) ||
            !rd(0x284,rx0) || !rd(0x288,rx1)) return stop("mmio");
        if (!gran && !tx0 && !tx1 && !rx0 && !rx1) {
            if (!io->write(ecEngine,0x260,0x7f8feu) || !io->write(ecEngine,0x264,0xffefeu) ||
                !io->write(ecEngine,0x284,0x7f8feu) || !io->write(ecEngine,0x288,0xffefeu))
                return stop("mmio");
            tx0=rx0=0x7f8feu; tx1=rx1=0xffefeu;
        }
        width=0;
        if (!gran && tx0==rx0 && tx1==rx1) {
            if (tx0==0x7f8feu && tx1==0xffefeu) width=4;
            if (tx0==0xffu && !tx1) width=1;
        }
        if (!width) return stop("fifo",EcResult::Blocked);
        armed=true;
        return stop("ready",EcResult::Sample);
    }

    bool ack(unsigned observed) {
        const unsigned bits=observed&clearable;
        return !bits || io->write(ecEngine,0x618,bits);
    }
    bool quietIrq(unsigned &observed) {
        if (!rd(0x610,observed)) return false;
        if (observed && !(observed & ~rxBenign)) {
            if (!ack(observed) || !rd(0x610,observed)) return false;
        }
        return true;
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
            io->delay(Safety::pollDelayUs);
        }
        return false;
    }
    bool finish() {
        // Require both sequencers and both FIFOs idle, with M_CMD_DONE and all
        // error/control bits clear. QUPv3 GENI I2C RX can hold benign rxBenign
        // status bits after 0x618 clear until the next master command starts.
        for (unsigned i=0;i<Safety::ecDrainPolls;++i) {
            bool free;
            unsigned pending;
            if (!idle(free) || !rd(0x610,pending)) return false;
            if (pending&errors) { lastIrq|=pending; return false; }
            if (free && !(pending & ~rxBenign)) {
                if (pending && !ack(pending)) return false;
                return true;
            }
            io->delay(Safety::pollDelayUs);
        }
        return false;
    }
    bool recover() {
        if (!issued) return false;
        unsigned pending;
        if (!rd(0x610,pending) || (pending&2u)) return false; // overrun: ownership ambiguous
        lastIrq|=pending;
        for (unsigned attempt=0;attempt<Safety::recoveryStages;++attempt) {
            bool running;
            if (!ownerActive(running)) return false;
            if (!running) break;
            const unsigned op=attempt ? abortCmd : cancelCmd;
            if (!io->write(ecEngine,0x604,op)) return false;
            controls|=op;
            if (waitInactive(Safety::recoveryPolls)) break;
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
    bool pushTx(const uint8_t *tx,unsigned len) {
        for (unsigned k=0;k<len;k+=width) {
            unsigned word=0;
            for (unsigned b=0;b<width && k+b<len;++b)
                word|=unsigned(tx[k+b])<<(8*b);
            if (!io->write(ecEngine,0x700,word)) return false;
        }
        return true;
    }
    EcResult writeStmp(unsigned channel,unsigned tempDC) {
        const unsigned command=(1u<<27)|addr;
        const uint8_t payload[6]={0xfbu,0x20u,uint8_t(channel),0x02u,uint8_t(tempDC&0xffu),uint8_t((tempDC>>8)&0xffu)};
        if (!io->write(ecEngine,0x26c,6) || !io->write(ecEngine,0x600,command)) return stop("mmio");
        issued=command;
        if (!pushTx(payload,6)) return stop("mmio");
        for (unsigned n=0;n<Safety::ecPhasePolls;++n) {
            unsigned event;
            if (!rd(0x610,event)) return stop("mmio");
            lastIrq|=event;
            if ((event&(errors&~(nack|failure))) || ((event&failure) && !(event&nack)))
                return stop("bus");
            if (event&nack) return stop("nack",EcResult::Invalid);
            if (!(event&done)) { io->delay(Safety::pollDelayUs); continue; }
            if (!ack(event)) return stop("mmio");
            if (!finish()) return stop("drain");
            return EcResult::Sample;
        }
        return stop("timeout");
    }
    EcResult sendTempChannel(unsigned channel,unsigned tempDC) {
        issued=lastIrq=controls=0;
        if (channel<stmpPrimaryChannel || channel>stmpAuxLast ||
            tempDC<Safety::stmpMinDC || tempDC>Safety::stmpMaxDC)
            return stop("range",EcResult::Invalid);
        if (!armed) return stop("closed");
        armed=false;
        bool free;
        if (!idle(free) || !quietIrq(irq)) return stop("mmio");
        if (!free) return stop("busy",EcResult::Occupied);
        if (irq & ~rxBenign) return stop("irq",EcResult::Blocked);
        EcResult result=writeStmp(channel,tempDC);
        if (result!=EcResult::Sample) {
            if (issued && !recover()) return stop("unclean");
            if (controls || (lastIrq&(errors&~(nack|failure)))) result=EcResult::Fatal;
        }
        issued=0;
        return result;
    }
    EcResult sendTemp(unsigned tempDC) {
        return sendTempChannel(stmpPrimaryChannel,tempDC);
    }
    EcResult phase(bool read,unsigned &bytes) {
        const unsigned command=((read?2u:1u)<<27)|addr|(read?0u:4u);
        if (!io->write(ecEngine,0x600,command)) return stop("mmio");
        issued=command;
        if (!read) {
            const uint8_t req[3]={0xfbu,0x22u,0x00u};
            if (!pushTx(req,3)) return stop("mmio");
        }
        for (unsigned n=0;n<Safety::ecPhasePolls;++n) {
            unsigned event;
            if (!rd(0x610,event)) return stop("mmio");
            lastIrq|=event;
            if ((event&(errors&~(nack|failure))) || ((event&failure) && !(event&nack)))
                return stop("bus");
            if (event&nack) return stop("nack",EcResult::Invalid);
            if (!(event&done)) { io->delay(Safety::pollDelayUs); continue; }
            if (!read) {
                // STOP_STRETCH holds the combined transfer open. No full
                // idle check here and no delay for the secondary sequencer.
                unsigned tx;
                if (!ack(event) || !waitInactive(Safety::ecStretchPolls) || !rd(0x800,tx) || (tx&0xfffffff))
                    return stop("tx");
                return EcResult::Sample;
            }
            unsigned status,used=0;
            if (!rd(0x804,status)) return stop("mmio");
            const unsigned words=status&0x1ffffff, tail=(status>>28)&7;
            if (words>3 || (width==4 && words>1)) return stop("overflow");
            if ((status>>31) && tail>width) return stop("length");
            for (unsigned j=0;j<words;++j) {
                unsigned word;
                if (!rd(0x780,word)) return stop("mmio");
                const unsigned take=(j+1==words && (status>>31) && tail) ? tail : width;
                if (take>width) return stop("length");
                for (unsigned k=0;k<take && used<3;++k) {
                    bytes=(bytes<<8)|((word>>(8*k))&255);
                    ++used;
                }
            }
            if (!ack(event)) return stop("mmio");
            if (!finish()) return stop("drain");
            if (used!=3) return stop("reply",EcResult::Invalid);
            return EcResult::Sample;
        }
        return stop("timeout");
    }
    EcResult query(unsigned &bytes) {
        bytes=issued=lastIrq=controls=0;
        if (!armed) return stop("closed");
        armed=false;
        bool free;
        if (!idle(free) || !quietIrq(irq)) return stop("mmio");
        if (!free) return stop("busy",EcResult::Occupied);
        if (irq & ~rxBenign) return stop("irq",EcResult::Blocked);
        // Prime both lengths before the stretched interval.
        if (!io->write(ecEngine,0x26c,3) || !io->write(ecEngine,0x270,3)) return stop("mmio");
        EcResult result=phase(false,bytes);
        if (result==EcResult::Sample) result=phase(true,bytes);
        if (result!=EcResult::Sample) {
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
