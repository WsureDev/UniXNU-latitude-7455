// SPDX-License-Identifier: MIT
#pragma once
#include "DellPcieWifi.h"

// Scoped, CPU-only WCN7850 register access. See X1EWifiProbe.cpp W3 at
// sqlsec/Snapdragon-Hackintosh e1ce8a0, Linux drivers/bus/mhi/common.h
// and drivers/pci/controller/dwc/pcie-designware.{c,h}. No register window
// select, serial number, MSI programming, root writes, bus mastering or DMA.
namespace ThenaWifi {
namespace Pcie {
namespace W3 {
namespace Policy=Thena::Safety::Wifi;
constexpr uint32_t page=Policy::registerBytes, first=Policy::barFirst;
constexpr uint32_t slot=Policy::outboundSlot, ob=atu+slot*regionStride;
constexpr uint32_t commandMask=0xffff, versionNumber=0x8f8;
static_assert(slot<atuBytes/regionStride && !(first%page) && page<=Policy::barLast-first+1,
              "one control page in the allocated BAR and a real outbound slot");

// All map lengths and all possibly writable locations are known before
// the first write. No translation register is edited under a live decoder.
constexpr uint32_t fields[]={baseLo,baseHi,limitLo,targetLo,targetHi,ctrl1};
constexpr uint32_t desired[]={first,0,Policy::barLast,first,0,memType};
constexpr unsigned fieldCount=sizeof(fields)/sizeof(*fields);
static_assert(fieldCount==sizeof(desired)/sizeof(*desired),"decoder field values");

inline const char *blocked(const Handoff &h) {
    if(!matchesBar(h.barLo,h.barHi))return "bar";
    if(!h.slaveBytes || (h.slaveBytes&(h.slaveBytes-1)))return "alias";
    const auto mask=h.slaveBytes-1;
    if(!((first^dbi)&mask) || !((first^atu)&mask) || !((first^cfg)&mask))return "alias";
    if(!h.bridge.covers(sampledBar) || !(h.rp.commandStatus&memoryEnable))return "bridge";
    if((h.rp.commandStatus|h.ep.commandStatus)&busMaster)return "master";
    if(!h.rp.pm || !h.ep.pm || h.rp.dState || h.ep.dState)return "power";
    if(!h.rp.aer || !h.ep.aer || h.rp.ue || h.ep.ue)return "aer";
    if(h.ep.msiControl&msiEnable)return "msi";
    if(h.ep.commandStatus&commandMask&~memoryEnable)return "command";
    if(h.route.state==MemRoute::Identity)return nullptr;
    if(h.route.state!=MemRoute::Unmapped)return "route";
    if(h.regions[slot].control || (h.ep.commandStatus&memoryEnable))return "busy";
    return nullptr;
}

struct Result {
    const char *reason="ok";
    bool attempted=false,borrowed=false,touchedCommand=false,restoredCommand=true,restoredAtu=true;
    uint32_t version=0;
    bool mhi=false,bhi=false,post=false;
    uint32_t length=0,ver=0,config=0,chdb=0,erdb=0,bhiOff=0,bhieOff=0,ctrl=0,status=0;
    uint32_t ee=0,bootStatus=0,error=0,rpUe=0,rpCe=0,epUe=0,epCe=0;

    template<class Log> void report(Log &io) const {
        io.row("\nThena WLAN w3 reason=%s dwc=%x attempted=%u borrowed=%u ep_write=%u ep_restored=%u atu_restored=%u\n",
               reason,version,unsigned(attempted),unsigned(borrowed),unsigned(touchedCommand),
               unsigned(restoredCommand),unsigned(restoredAtu));
        if(mhi)io.row("\nThena WLAN mhi len=%x ver=%x cfg=%x chdb=%x erdb=%x bhi=%x bhie=%x ctrl=%x status=%x\n",
                      length,ver,config,chdb,erdb,bhiOff,bhieOff,ctrl,status);
        if(bhi)io.row("\nThena WLAN bhi ee=%x status=%x error=%x\n",ee,bootStatus,error);
        if(post)io.row("\nThena WLAN w3 rp_ue=%x rp_ce=%x ep_ue=%x ep_ce=%x\n",rpUe,rpCe,epUe,epCe);
    }
};

template<class IO> struct Transaction {
    IO &io;
    const Handoff &h;
    Result &r;
    uint32_t saved[fieldCount]={};
    unsigned changed=0;
    bool armed=false;

    bool same(uint32_t address,uint32_t expected,uint32_t mask=~0u) {
        uint32_t v;
        return io.read(address,v) && (v&mask)==(expected&mask);
    }
    bool stableRoot() {
        uint32_t v;
        if(!same(dbi,rootId) || !same(dbi+command,h.rp.commandStatus,commandMask) ||
           !same(dbi+busNumbers,h.buses) || !same(dbi+bridgeMem,h.bridge.raw) ||
           !same(dbi+h.rp.pm+pmControl,0,dStateMask))return false;
        // Confirm the same CFG0 decoder and all other active routes before
        // going downstream. Ignore the borrowed region only while we own it.
        for(unsigned i=0;i<atuBytes/regionStride;++i) {
            if(i==slot && r.borrowed)continue;
            const auto &a=h.regions[i];
            const auto b=atu+i*regionStride;
            if(!same(b+ctrl2,a.control))return false;
            if(!(a.control&enable))continue;
            if(!same(b+ctrl1,a.type) || !same(b+baseLo,a.lo) || !same(b+baseHi,a.hi) ||
               !same(b+limitLo,a.limit) || !same(b+targetLo,a.tl) || !same(b+targetHi,a.th) ||
               ((a.type&largeRegion) && !same(b+limitHi,a.upper)))return false;
        }
        if(!io.read(dbi+h.rp.pcie+linkControl,v))return false;
        const uint32_t link=v>>16;
        return (link&linkActive) && !(link&training) && (link&speedMask) && ((link>>4)&widthMask);
    }
    bool sameEndpoint() {
        return stableRoot() && same(cfg,wifiId) && same(cfg+subsystem,wifiSubsystem) &&
               same(cfg+bar0,h.barLo) && same(cfg+bar1,h.barHi) &&
               same(cfg+h.ep.pm+pmControl,0,dStateMask);
    }
    bool unmoved() {
        return sameEndpoint() && same(cfg+command,h.ep.commandStatus,commandMask) &&
               same(dbi+h.rp.aer+aerUncorrectable,0) && same(cfg+h.ep.aer+aerUncorrectable,0) &&
               (!h.ep.msi || same(cfg+h.ep.msi,h.ep.msiControl<<16,msiEnable<<16));
    }
    bool programmed() {
        if(!r.borrowed)return true;
        if(!same(ob+ctrl2,enable))return false;
        for(unsigned i=0;i<fieldCount;++i)if(!same(ob+fields[i],desired[i]))return false;
        return true;
    }
    const char *install() {
        if(!same(ob+ctrl2,0))return "slot";
        for(unsigned i=0;i<fieldCount;++i)
            if(!io.read(ob+fields[i],saved[i]))return "save";
        // No claim on a disabled special-purpose region. With a 32-bit
        // aperture no upper limit expansion or 64-bit translation is needed.
        if(saved[fieldCount-1]&~(typeMask|digest))return "mode";
        if(!same(ob+ctrl2,0))return "slot";
        r.borrowed=true;
        for(unsigned i=0;i<fieldCount;++i) {
            changed=i+1; // A guarded write can fault after the store.
            if(saved[i]!=desired[i] && !io.write(ob+fields[i],desired[i]))return "program";
            if(!same(ob+fields[i],desired[i]))return "alignment";
        }
        if(!same(ob+ctrl2,0))return "slot";
        armed=true;
        if(!io.write(ob+ctrl2,enable) || !programmed())return "enable";
        return nullptr;
    }
    bool undoWindow() {
        // A failed disable must not be followed by live decoder rewrites.
        if(armed) {
            uint32_t control;
            if(!io.read(ob+ctrl2,control) || (control && control!=enable))return false;
            if(control)io.write(ob+ctrl2,0);
        }
        if(!same(ob+ctrl2,0))return false;
        bool ok=true;
        while(changed) {
            const auto i=--changed;
            if(saved[i]!=desired[i])io.write(ob+fields[i],saved[i]);
            if(!same(ob+fields[i],saved[i]))ok=false;
        }
        return same(ob+ctrl2,0) && ok;
    }
    bool undoCommand() {
        if(!sameEndpoint())return false;
        uint32_t now;
        if(!io.read(cfg+command,now))return false;
        const auto initial=h.ep.commandStatus&commandMask;
        if((now&commandMask)==initial)return true;
        if((now&commandMask)!=(initial|memoryEnable))return false;
        io.write(cfg+command,initial);
        return same(cfg+command,initial,commandMask);
    }
    const char *sample() {
        if(!io.read(dbi+versionNumber,r.version) || !unmoved())return "handoff";
        r.attempted=true;
        if(h.route.state==MemRoute::Unmapped) {
            const char *failure=install();
            if(failure)return failure;
            if(!unmoved())return "changed";
        }
        // The high half of this config dword contains W1C status bits.
        // Supply zero there on both writes. Never add PCI_COMMAND_MASTER.
        if(!(h.ep.commandStatus&memoryEnable)) {
            r.touchedCommand=true;
            if(!io.write(cfg+command,(h.ep.commandStatus&commandMask)|memoryEnable))return "mse";
        }
        if(!programmed() || !sameEndpoint() || !same(cfg+command,memoryEnable,commandMask))
            return "decode";
        auto read=[this](uint32_t offset,uint32_t &v) {
            return !(offset%sizeof(v)) && offset<=page-sizeof(v) &&
                   io.read(first+offset,v) && v!=~0u;
        };
        // MHI fixed header through MHISTATUS. The BHI offset is data,
        // never a physical address. Do not follow other device pointers.
        if(!read(0x00,r.length) || !read(0x08,r.ver) || !read(0x10,r.config) ||
           !read(0x18,r.chdb) || !read(0x20,r.erdb) || !read(0x28,r.bhiOff) ||
           !read(0x2c,r.bhieOff) || !read(0x38,r.ctrl) || !read(0x48,r.status))return "mhi";
        r.mhi=true;
        constexpr unsigned headerEnd=0xa4+sizeof(uint32_t); // MHIDATALIMIT_HIGHER
        constexpr unsigned execEnv=0x28,bhiStatus=0x2c,errCode=0x30;
        if(!r.ver || !r.length)return "header";
        if(r.bhiOff<headerEnd || r.bhiOff%sizeof(uint32_t) ||
           r.bhiOff>page-errCode-sizeof(uint32_t))return "offset";
        if(!read(r.bhiOff+execEnv,r.ee) || !read(r.bhiOff+bhiStatus,r.bootStatus) ||
           !read(r.bhiOff+errCode,r.error))return "bhi";
        r.bhi=true;
        return "ok";
    }
    void run() {
        if(const char *reason=blocked(h)){r.reason=reason;return;}
        if(!io.open(h.route.state==MemRoute::Unmapped,!(h.ep.commandStatus&memoryEnable))) {
            r.reason="map";return;
        }
        r.reason=sample();
        if(r.touchedCommand)r.restoredCommand=undoCommand();
        if(r.borrowed)r.restoredAtu=undoWindow();
        // Only read downstream status if the same route still exists.
        if(r.attempted && r.restoredAtu && sameEndpoint()) {
            r.post=io.read(dbi+h.rp.aer+aerUncorrectable,r.rpUe) &&
                   io.read(dbi+h.rp.aer+aerCorrectable,r.rpCe) &&
                   io.read(cfg+h.ep.aer+aerUncorrectable,r.epUe) &&
                   io.read(cfg+h.ep.aer+aerCorrectable,r.epCe);
        }
    }
};
} // namespace W3
} // namespace Pcie
} // namespace ThenaWifi
