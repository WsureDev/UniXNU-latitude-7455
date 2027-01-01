// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// X1E80100 Dell Thena WCN7850 handoff. All samples are passive. Only the
// TLMM and GCC addresses below are eligible. A disabled PCIe fabric can
// hang even on a read, so this interface exposes no DBI, iATU, BAR or PHY
// access. In particular nothing here touches the NVMe controller on PCIe6a.
// Linux references and the tested PCI identity are in docs/thena-desktop.md.
namespace ThenaWifi {
constexpr uint32_t tlmmBase=0x0f100000, gccBase=0x00100000; // hamoa.dtsi
constexpr uint32_t pinStride=0x1000; // pinctrl-x1e80100.c REG_SIZE
enum Pin { Rail, Wlan, Bt, PerstN, ClkreqN, WakeN, PinCount };
// x1-dell-thena.dtsi: WCN_3P3, WLAN_EN, BT_EN, PCIe4 PERST#, CLKREQ#, WAKE#.
constexpr unsigned pins[PinCount]={214,117,116,146,147,148};
enum Domain { Controller, Phy, DomainCount };
// gcc-x1e80100.c marks BOTH regulators POLL_CFG_GDSCR. gdsc.c reads
// CFG_GDSCR at +4, not PWR_ON from the software control register.
constexpr uint32_t domainOffsets[DomainCount]={0x6b004,0x6c000};
constexpr uint32_t cfgDelta=4, powerUp=1u<<16, powerDown=1u<<15;
enum Clock { Slave, Master, Config, Aux, Pipe, SlaveQ2A, NorthSf, NorthAhb,
             PhyRate, PipeDiv2, ClockCount };
// PCIe4 controller and PHY CBCR offsets from gcc-x1e80100.c. The last
// three vote registers live outside the low seven bits of GCC_APCS_CLK_BR_ENA.
struct Branch {uint32_t cbcr, vote, bit;};
constexpr Branch clocks[ClockCount]={
    {0x6b01c,0x52008,0}, {0x6b028,0x52008,1}, {0x6b034,0x52008,2},
    {0x6b038,0x52008,3}, {0x6b044,0x52008,4}, {0x6b018,0x52008,5},
    {0x10014,0x52008,6}, {0x1002c,0x52028,22},
    {0x6b050,0x52000,22}, {0x6b054,0x52010,27}
};
static_assert(ClockCount<=32,"branch bitmap");
constexpr uint32_t clockOff=1u<<31; // clk-branch.h CBCR_CLK_OFF
struct Sample {
    const char *pin[PinCount];
    const char *domain[DomainCount];
    uint32_t cbcrValid,off,voteValid,voted;
};
inline const char *pinState(unsigned index,uint32_t ctrl,uint32_t level) {
    // 10 mux functions starting at bit 2, output enable at bit 9. Read
    // the output latch for outputs and the sampled input for inputs.
    const unsigned mux=(ctrl>>2)&0xf;
    if(index==ClkreqN && mux==1) return (level&1) ? "clk1":"clk0";
    if(mux) return "alternate";
    if(ctrl&(1u<<9)) return (level&2) ? "out1":"out0";
    return (level&1) ? "in1":"in0";
}
inline const char *domainState(uint32_t v) {
    switch(v&(powerUp|powerDown)) {
        case powerUp: return "up";
        case powerDown: return "down";
        case 0: return "neither";
        default: return "both";
    }
}
template<class Reader> Sample observe(Reader &io) {
    Sample s={};
    for(unsigned i=0;i<PinCount;++i) {
        uint32_t ctl,level;
        const auto addr=tlmmBase+pins[i]*pinStride;
        s.pin[i]=(io.read(addr,ctl) && io.read(addr+4,level))
                  ? pinState(i,ctl,level) : "unknown";
    }
    for(unsigned i=0;i<DomainCount;++i) {
        uint32_t v;
        s.domain[i]=io.read(gccBase+domainOffsets[i]+cfgDelta,v) ? domainState(v) : "unknown";
    }
    // Keep raw CLK_OFF observations separate from votes. Several branches
    // use BRANCH_HALT_SKIP or hardware gating. No link inference is valid.
    for(unsigned i=0;i<ClockCount;++i) {
        uint32_t v;
        if(io.read(gccBase+clocks[i].cbcr,v)) {
            s.cbcrValid|=1u<<i;
            if(v&clockOff)s.off|=1u<<i;
        }
    }
    // Snapshot a shared vote register once for all of its branches.
    for(unsigned i=0;i<ClockCount;++i) {
        if(i && clocks[i].vote==clocks[i-1].vote)continue;
        uint32_t v;
        if(!io.read(gccBase+clocks[i].vote,v))continue;
        for(unsigned j=i;j<ClockCount && clocks[j].vote==clocks[i].vote;++j) {
            s.voteValid|=1u<<j;
            if(v&(1u<<clocks[j].bit))s.voted|=1u<<j;
        }
    }
    return s;
}
} // namespace ThenaWifi
