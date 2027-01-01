// SPDX-License-Identifier: MIT
// Exercise the native mapping and restoration code on synthetic pages.
// The simulated PCI command register implements W1C status semantics.
#include <cassert>
#include <cstdio>
#include <array>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "DellWifiBar.h"
using namespace ThenaWifi::Pcie;
namespace w=W3;
static constexpr unsigned kIOMapAnywhere=1,kIOMapInhibitCache=2,kIOMapReadOnly=4;
static unsigned mapFailure,opened,active,writeFault,accessFault,reads,writes,barReads;
static bool lateFault,alignFault,loseOwner,dropDecoder;
static std::string logRows;
using Words=std::array<uint32_t,w::page/sizeof(uint32_t)>;
static std::map<uint32_t,Words> mem;
static std::set<uint32_t> writable;
static uint32_t &at(uint32_t address) {
    assert(!(address%4));
    return mem.at(address&~(w::page-1))[(address%w::page)/4];
}
struct IOMemoryMap {
    uint32_t base;
    uint64_t getPhysicalAddress(){return base;}
    uint64_t getLength(){return w::page;}
    uintptr_t getVirtualAddress(){return reinterpret_cast<uintptr_t>(mem.at(base).data());}
    void release(){assert(active);--active;writable.erase(base);delete this;}
};
struct IODeviceMemory {
    uint32_t base;
    static IODeviceMemory *withRange(uint32_t pa,unsigned bytes) {
        assert(mem.count(pa) && bytes==w::page);
        return new IODeviceMemory{pa};
    }
    IOMemoryMap *map(unsigned flags) {
        if(++opened==mapFailure)return nullptr;
        if(!(flags&kIOMapReadOnly)) {
            assert(base==atu || base==cfg);
            assert(writable.insert(base).second);
        }
        ++active;
        return new IOMemoryMap{base};
    }
    void release(){delete this;}
};
static uint32_t addr(const volatile uint32_t *p) {
    assert(active==mem.size());
    for(auto &m:mem) {
        const auto v=reinterpret_cast<uintptr_t>(p),base=reinterpret_cast<uintptr_t>(m.second.data());
        if(v>=base && v-base<w::page)return uint32_t(m.first+v-base);
    }
    assert(false);return 0;
}
extern "C" bool yoga_safe_mmio_rd32(const volatile uint32_t *p,uint32_t *value,uint64_t *) {
    const auto a=addr(p);
    if(++reads==accessFault)return false;
    if(a>=w::first) {
        ++barReads;
        assert((at(cfg+command)&0xffff)==memoryEnable && !(at(dbi+command)&busMaster));
        assert(at(atu+ctrl2)&enable);
        for(unsigned i=0;i<w::fieldCount;++i)assert(at(atu+w::fields[i])==w::desired[i]);
        const auto o=a-w::first;
        assert(o==0 || o==8 || o==16 || o==24 || o==32 || o==40 || o==44 ||
               o==56 || o==72 || o==0x128 || o==0x12c || o==0x130);
        if(loseOwner && o==0x130)at(cfg+command)|=busMaster;
    }
    *value=at(a);
    return true;
}
extern "C" bool yoga_safe_mmio_wr32(volatile uint32_t *p,uint32_t v,uint64_t *) {
    const auto a=addr(p);
    assert(writable.count(a&~(w::page-1)));
    const bool fault=++writes==writeFault;
    if(fault && !lateFault)return false;
    if(a==cfg+command) {
        assert(!(v&~memoryEnable));
        at(a)=((at(a)&0xffff0000u)&~v)|(v&0xffff);
    } else if(a==atu+ctrl2) {
        assert(v==enable || !v);
        if(v || !dropDecoder)at(a)=v;
    } else {
        assert(a>=atu && a<=atu+targetHi && !at(atu+ctrl2));
        at(a)=alignFault && a==atu+baseLo && v==w::first ? v+w::page : v;
    }
    return !fault;
}
extern "C" void dell_bootlog_row(const char *p,unsigned n) {
    assert(!active && n<=512);logRows.append(p,n);
}
#include "ThenaWlanFixture.inc"

static Handoff fixture() {
    mem.clear();
    for(auto pa:{dbi,atu,cfg,w::first})mem[pa]={};
    Handoff h{};
    h.slaveBytes=0x1000000;
    h.rp.pcie=h.ep.pcie=0x70;h.rp.pm=h.ep.pm=0x40;
    h.rp.aer=h.ep.aer=0x100;h.ep.msi=0x50;
    h.rp.commandStatus=at(dbi+command)=0x100003;
    h.ep.commandStatus=at(cfg+command)=0xf8100000;
    h.bridge.raw=at(dbi+bridgeMem)=0x7c507c40;
    h.buses=at(dbi+busNumbers)=0x10100;
    at(dbi+w::versionNumber)=0x3531302a;
    at(dbi+0x80)=0xf0230000;
    at(dbi)=rootId;at(cfg)=wifiId;at(cfg+subsystem)=wifiSubsystem;
    h.barLo=at(cfg+bar0)=w::first|nonPrefetchMem64;
    // A disabled slot with stale data and the live CFG0 region from 6581.
    at(atu+ctrl1)=cfg0;
    for(unsigned o:{8u,12u,16u,20u,24u})at(atu+o)=0xfeed0000|o;
    const auto b=atu+2*regionStride;
    at(b+ctrl1)=cfg0;at(b+ctrl2)=enable;at(b+baseLo)=cfg;
    at(b+limitLo)=cfg+0xfffff;at(b+targetLo)=cfgTarget;
    h.regions[2]={enable,cfg0,cfg,0,cfg+0xfffff,cfgTarget,0,0};
    at(w::first)=0x100;at(w::first+8)=0x1000000;at(w::first+40)=0x100;
    return h;
}
static w::Result exercise(const Handoff &h) {
    const auto original=mem;
    opened=reads=writes=barReads=0;
    logRows.clear();
    w::Result result;
    {
        BarPages pages;
        w::Transaction<BarPages> task{pages,h,result};
        task.run();
    }
    BoardReader output;result.report(output);
    assert(!active && writable.empty());
    assert(!logRows.empty());
    if(result.restoredCommand && result.restoredAtu)assert(mem==original);
    return result;
}
int main() {
    auto h=fixture();
    const auto ok=exercise(h);
    assert(ok.borrowed && ok.touchedCommand && ok.mhi && ok.bhi && ok.post);
    assert(ok.restoredCommand && ok.restoredAtu && barReads==12);
    assert(logRows.find("w3 reason=ok")!=std::string::npos);
    const auto stores=writes,loads=reads,maps=opened;
    // Failed page mappings cannot leave a write behind.
    for(unsigned i=1;i<=maps;++i) {
        mapFailure=i;assert(!exercise(h).attempted && !writes && !barReads);
    }
    mapFailure=0;
    // Fail every load and each store, including faults after a write.
    for(unsigned i=1;i<=loads;++i) {
        accessFault=i;h=fixture();exercise(h);
    }
    accessFault=0;
    for(unsigned i=1;i<=stores;++i)for(bool late:{false,true}) {
        writeFault=i;lateFault=late;h=fixture();auto r=exercise(h);
        if(!r.restoredAtu || !r.restoredCommand)assert(!late);
    }
    writeFault=0;
    h=fixture();alignFault=true;
    assert(!exercise(h).mhi && !barReads);alignFault=false;
    dropDecoder=true;
    assert(!exercise(h).restoredAtu && at(atu+ctrl2)==enable);
    dropDecoder=false;
    h=fixture();loseOwner=true;
    assert(!exercise(h).restoredCommand && (at(cfg+command)&busMaster));loseOwner=false;
    h=fixture();at(dbi+0x80)=0;assert(!exercise(h).attempted && !writes);
    h=fixture();at(atu+2*regionStride+baseLo)=0;assert(!exercise(h).attempted && !writes);
    h=fixture();at(cfg+command)|=busMaster;assert(!exercise(h).attempted && !writes);
    h=fixture();h.regions[0].control=enable;assert(!exercise(h).attempted && !opened);
    h=fixture();h.ep.dState=3;assert(!exercise(h).attempted && !opened);
    h=fixture();h.ep.msiControl=1;assert(!exercise(h).attempted && !opened);
    h=fixture();h.rp.ue=1;assert(!exercise(h).attempted && !opened);
    h=fixture();h.slaveBytes=0x400000;assert(!exercise(h).attempted && !opened);
    h=fixture();h.route.state=MemRoute::Translated;assert(!exercise(h).attempted && !opened);
    h=fixture();h.bridge.raw=0x7c407c40;assert(!exercise(h).attempted && !opened);
    h=fixture();++h.barLo;assert(!exercise(h).attempted && !opened);
    h=fixture();h.rp.commandStatus|=busMaster;assert(!exercise(h).attempted && !opened);
    h=fixture();h.ep.commandStatus|=busMaster;assert(!exercise(h).attempted && !opened);
    for(auto o:{0u,0x48u,0x101u,w::page-0x30,~3u}) {
        h=fixture();at(w::first+40)=o;
        const auto r=exercise(h);assert(r.mhi && !r.bhi && barReads==9);
    }
    // With an existing identity route neither the decoder nor (if already
    // active) MSE must be touched. DMA_BYPASS does not exclude CPU accesses.
    h=fixture();at(atu+ctrl2)=enable|dmaBypass;
    for(unsigned i=0;i<w::fieldCount;++i)at(atu+w::fields[i])=w::desired[i];
    h.regions[0]={enable|dmaBypass,0,w::first,0,0x7c5fffff,w::first,0,0};
    h.route.add(1,0,enable|dmaBypass,sampledBar,w::first);
    assert(h.route.state==MemRoute::Identity && exercise(h).bhi && writes==2);
    h.ep.commandStatus=at(cfg+command)|=memoryEnable;
    assert(exercise(h).bhi && !writes);
    std::printf("PASS Latitude W3 mappings, MHI/BHI, %u read and %u before/after store fault sites, rollback and owner conflicts\n",loads,stores);
}
