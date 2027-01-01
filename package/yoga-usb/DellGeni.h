// SPDX-License-Identifier: MIT
#pragma once
#include "DellInput.h"
#include "DellSafety.h"

namespace Thena {
constexpr uint32_t engine = 0x00b80000; // QUP0 SE0, not the EC on SE5
constexpr uint32_t tlmm = 0x0f100000;
constexpr uint32_t pin(unsigned n) { return tlmm + n*4096; }
constexpr uint32_t gcc = 0x00100000;
constexpr uint32_t functional = gcc+0x42000;
constexpr uint32_t ahb = gcc+0x23000;
constexpr uint32_t votes = gcc+0x52000;

enum Stage : unsigned {
    Idle, Pins, Clocks, Protocol, Busy, Fifo, Timing, Config, Available,
    Tx, TxDone, Rx, Short, Complete, Fault, Cancel, Timeout, BusError
};

// One owner, FIFO only. Do not take over a running command, reprogram
// pinmux or the clock tree, enable a GIC line, or probe other slaves.
template<class Io> struct Bus {
    Io *io;
    Stage stage;
    bool broken;
    uint32_t pins[4], vote, s0, parent, proto, clk, scl, state, rxDepth, last;
    uint32_t inheritedMask, added, m, s, core, twice, disabled, sel, txLevel, rxLevel;
    static constexpr uint32_t cancelCmd=1u<<2, abortCmd=1u<<1; // bit 0 disables the master
    unsigned done, errors, checkedReg[Ports], checkedSize[Ports];
    unsigned reportReg[Ports], dataReg[Ports];
    static constexpr uint32_t active = 0x1001, irqErrors = 0x33007e3e;
    static constexpr uint32_t cmd = 0x600, irq = 0x610, clear = 0x618, count = 0x804;
    bool fail(Stage s) { stage = s; broken = true; return false; }
    bool read(uint32_t base, unsigned off, uint32_t &v) {
        return (!broken && io->read(base,off,v)) || fail(Fault);
    }
    bool wr(unsigned reg, uint32_t v) {
        return (!broken && io->write(engine,reg,v)) || fail(Fault);
    }
    bool rd(unsigned reg, uint32_t &v) { return read(engine,reg,v); }
    bool low(Port p, bool &asserted) {
        uint32_t v;
        if (p>=Ports || !read(pin(p==Keys ? 67 : 3),4,v)) return false;
        asserted = !(v&1);
        return true;
    }
    bool open(Io &access) {
        *this = {};
        io = &access;
        stage = Pins;
        if (!read(pin(0),0,pins[0]) || !read(pin(1),0,pins[1]) ||
            !read(pin(67),0,pins[2]) || !read(pin(3),0,pins[3])) return false;
        if ((pins[0]&0x3c)!=4 || (pins[1]&0x3c)!=4 ||
            (pins[2]&0x23c) || (pins[3]&0x23c)) return false;
        stage = Clocks;
        if (!read(votes,0x20,vote) || !read(functional,0x14,parent)) return false;
        // Only the TCXO parent at unity, with no fractional divider.
        if ((parent & 0x371e) || parent == 0xffffffffu || vote == 0xffffffffu) return false;
        // GCC QUP0 M/S AHB, core, core_2x and SE0 branch votes only.
        // No shared parent/divider change. Remember only the bits we added.
        const uint32_t need = 0x7c0;
        added = need & ~vote;
        if (added && !io->write(votes,0x20,vote|added)) return fail(Fault);
        io->delay(Safety::clockSettleUs);
        if (!read(ahb,0,m) || !read(ahb,4,s) || !read(ahb,8,core) ||
            !read(ahb,0x18,twice) || !read(functional,4,s0)) return false;
        if ((m|s|core|twice|s0) & 0x80000000u) return false;
        stage = Protocol;
        if (!rd(0x68,proto) || !rd(0x64,disabled) || !rd(0x7c,sel)) return false;
        if (((proto>>8)&255)!=3 || (disabled&1) || (sel&7)) return false;
        stage = Busy;
        if (!rd(0x40,state) || !rd(0x800,txLevel) || !rd(count,rxLevel)) return false;
        if ((state&active) || (txLevel&0x0fffffff) || (rxLevel&0x1ffffff)) return false;
        stage = Fifo;
        uint32_t param;
        if (!rd(0xe28,param)) return false;
        rxDepth=(param>>16)&0xff;
        if (rxDepth<Safety::fifoMinWords || rxDepth>Safety::fifoMaxWords) return false;
        stage = Timing;
        if (!rd(0x48,clk) || !rd(0x278,scl) || !rd(0xe1c,inheritedMask)) return false;
        // BIOS 2.17.0 I2C1.CLKD: TCXO 19200 kHz, divider 2, cycle 24,
        // high 5, low 12. Leave known-good lower-speed timing in place.
        const unsigned counters=(5u<<20)|(12u<<10)|24u;
        if (!clk && !scl) {
            if (!wr(0x48,0x21) || !wr(0x278,counters)) return false;
        } else if (!(clk&1) || !((clk>>4)&0xfff) || (scl&1023)<Safety::minCycleTicks ||
                   ((clk>>4)&0xfff)*(scl&1023)<Safety::hidMinSourceTicks) return false;
        stage = Config;
        // Poll master status with the wrapper's master interrupt masked.
        if (!wr(0xe1c,inheritedMask & ~4u) || !wr(0x258,0) ||
            !wr(0x260,0x7f8fe) || !wr(0x264,0xffefe) ||
            !wr(0x284,0x7f8fe) || !wr(0x288,0xffefe) || !wr(0x254,0) ||
            !wr(0x80c,0) || !wr(0x810,8) || !wr(0x814,rxDepth-1) ||
            !wr(clear,0xffffffffu) || !wr(0x614,irqErrors|0x4c000001u)) return false;
        stage = Available;
        return true;
    }
    bool stop(Stage reason) {
        ++errors;
        // No further commands after an indeterminate transfer. The loops
        // are bounded even if the device clock stops or status is stuck.
        if (!broken) {
            uint32_t v;
            if (rd(0x40,v) && (v&1)) {
                for (unsigned attempt=0; attempt<Safety::recoveryStages && !broken; ++attempt) {
                    if (!wr(0x604,attempt ? abortCmd : cancelCmd)) break;
                    for (unsigned n=0; n<Safety::recoveryPolls; ++n) {
                        io->delay(Safety::pollDelayUs);
                        if (!rd(0x40,v) || !(v&1)) break;
                    }
                    if (!(v&1)) break;
                }
            }
        }
        return fail(broken ? Fault : reason);
    }
    // Combined descriptor read, 4-byte HID command or an unaddressed
    // input read. The caller cannot ask this transport to scan an address.
    bool transfer(Port p, const uint8_t *tx, unsigned send, uint8_t *dst, unsigned n) {
        if (p>=Ports || (send && !tx) || (n && !dst) || n>inputMax ||
            !((!send && n>=2 && checkedSize[p]==n) || (send==2 && n==30 && get16(tx)==0x20) ||
              (send==4 && !n && checkedReg[p] && get16(tx)==checkedReg[p] && tx[2]==0 && (tx[3]==8 || tx[3]==1)))) return false;
        return exchange(p,tx,send,dst,n);
    }
    bool readReport(Port p, uint8_t (&dst)[reportMax]) {
        if (p>=Ports || !checkedSize[p] || !reportReg[p]) return false;
        const uint8_t reg[2]={uint8_t(reportReg[p]),uint8_t(reportReg[p]>>8)};
        return exchange(p,reg,2,dst,reportBytes(p));
    }
    // Only the onboard ELAN's verified Configuration/Input Mode feature.
    // HID over I2C SET_REPORT (Linux i2c_hid_set_or_send_report). The length
    // includes its own little-endian word, report ID and the 16-bit mode.
    // Microsoft PTP resets this selection on host reset or power cycle.
    bool selectPrecision(const ReportShape &shape) {
        if (!shape.hasInputMode || !checkedReg[Pad] || !dataReg[Pad]) return false;
        constexpr uint8_t feature=3, setReport=3, size=sizeof(uint16_t)+1+sizeof(uint16_t);
        const uint8_t tx[]={
            uint8_t(checkedReg[Pad]),uint8_t(checkedReg[Pad]>>8),
            uint8_t((feature<<4)|modeReportId),setReport,
            uint8_t(dataReg[Pad]),uint8_t(dataReg[Pad]>>8),
            size,0,modeReportId,precisionMode,0
        };
        // SE_HW_PARAM_0.TX_FIFO_DEPTH, in 32-bit words. Only queue the
        // feature when the whole packet fits in an empty FIFO.
        uint32_t param, level;
        if (!rd(0xe24,param) || !rd(0x800,level) ||
            (level&0x0fffffff) || ((param>>16)&0xff)*sizeof(uint32_t)<sizeof(tx)) return false;
        return exchange(Pad,tx,sizeof tx,nullptr,0,true);
    }

private:
    bool exchange(Port p,const uint8_t *tx,unsigned send,uint8_t *dst,unsigned n,bool optionalMode=false) {
        if (!io || broken || (stage!=Available && stage!=Complete)) return false;
        const uint32_t a = uint32_t(address(p))<<9;
        if (!rd(0x40,state)) return false;
        // We have not submitted a command. Never cancel another owner's work.
        if (state&active) return fail(Busy);
        if (send) {
            if (!wr(0x26c,send) || !wr(cmd,(1u<<27)|a|(n?4:0)) || !wr(0x80c,1)) return false;
            stage=Tx;
            for (unsigned poll=0; poll<Safety::hidTxPolls; ++poll) {
                if (!rd(irq,last)) return false;
                if (last && !wr(clear,last)) return false;
                if (last & irqErrors) {
                    // The optional mode may be NACKed. Only resume mouse
                    // reads after verified completion, idle engine and empty
                    // FIFO. Keep existing fault handling on uncertain state.
                    constexpr uint32_t nack=1u<<10, cmdFailed=1u<<3, cmdDone=1u;
                    if (optionalMode && (last&nack) && (last&cmdDone) &&
                        !(last&irqErrors&~(nack|cmdFailed)) && wr(0x80c,0) &&
                        rd(0x40,state) && !(state&active) &&
                        rd(0x800,txLevel) && !(txLevel&0x0fffffff)) {
                        stage=Complete;
                        return false;
                    }
                    return stop(BusError);
                }
                if ((last & (1u<<30)) && stage==Tx) {
                    for (unsigned i=0; i<send;) {
                        uint32_t word=0;
                        for (unsigned j=0; j<sizeof(word) && i<send; ++j,++i)
                            word |= uint32_t(tx[i]) << (8*j);
                        if (!wr(0x700,word)) return false;
                    }
                    if (!wr(0x80c,0)) return false;
                    stage=TxDone;
                }
                if (last&1) {
                    if (stage!=TxDone) return stop(Short);
                    stage=Complete;
                    break;
                }
                io->delay(Safety::pollDelayUs);
            }
            if (stage!=Complete) return stop(Timeout);
        }
        if (n) {
            stage=Rx;
            if (!wr(0x270,n) || !wr(cmd,(2u<<27)|a)) return false;
            unsigned used=0;
            // The 676-byte report descriptor takes about 15.3 ms at
            // 400 kHz and spans several FIFO fills. Drain it as it arrives.
            const unsigned budget=n>inputMax ? Safety::hidReportPolls : Safety::hidRxPolls;
            for (unsigned poll=0; poll<budget; ++poll) {
                if (!rd(irq,last)) return false;
                if (last && !wr(clear,last)) return false;
                if (last & irqErrors) return stop(BusError);
                uint32_t status;
                if (!rd(count,status)) return false;
                const unsigned wc=status&0x1ffffffu;
                if (wc>rxDepth || wc>((n-used+3)/4)) return stop(Short);
                for (unsigned j=0; j<wc; ++j) {
                    uint32_t word;
                    if (!rd(0x780,word)) return false;
                    const unsigned valid=(status>>28)&7;
                    const unsigned take=(j+1==wc && (status>>31) && valid) ? valid : 4;
                    if (take>4) return stop(Short);
                    for (unsigned k=0; k<take && used<n; ++k)
                        dst[used++]=static_cast<uint8_t>(word>>(8*k));
                }
                if (last&1) {
                    if (used!=n) return stop(Short);
                    stage=Complete;
                    break;
                }
                io->delay(Safety::pollDelayUs);
            }
            if (stage!=Complete) return stop(Timeout);
        }
        ++done;
        return true;
    }
public:
    bool identify(Port p, Endpoint &ep) {
        uint8_t id[30]={};
        const uint8_t reg[2]={0x20,0};
        ep={};
        if (p>=Ports) return false;
        checkedSize[p]=checkedReg[p]=reportReg[p]=dataReg[p]=0;
        if (!transfer(p,reg,2,id,sizeof id) || !ep.accept(p,id,sizeof id)) return false;
        checkedReg[p]=ep.command;
        checkedSize[p]=ep.size;
        reportReg[p]=ep.reportReg;
        dataReg[p]=ep.dataReg;
        return true;
    }
    bool powerOrReset(Port p, const Endpoint &ep, bool reset) {
        if (!ep.size || !ep.command) return false;
        const uint8_t tx[4]={uint8_t(ep.command),uint8_t(ep.command>>8),0,uint8_t(reset ? 1 : 8)};
        return transfer(p,tx,4,nullptr,0);
    }
};
} // namespace Thena
