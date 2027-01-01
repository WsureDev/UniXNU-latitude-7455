// SPDX-License-Identifier: MIT
// Exercise the actual board reader in memory. An unexpected access fails
// even if its value is unused. No PCIe endpoint or configuration mapping.
#include "DellWifi.h"
#include <cassert>
#include <cstdio>
#include <map>
#include <set>
#include <string>
using namespace ThenaWifi;

static std::map<uint32_t,uint32_t> reg;
static std::set<uint32_t> seen;
static std::string records;
static uint32_t active,missing,fault;
static bool held;
static unsigned opened,closed;
constexpr unsigned kIOMapAnywhere=1, kIOMapInhibitCache=2, kIOMapReadOnly=4;
struct IOMemoryMap {
    uint64_t getPhysicalAddress(){return active;}
    uint64_t getLength(){return 4096;}
    uintptr_t getVirtualAddress(){return active;}
    void release(){assert(held);held=false;++closed;}
};
struct IODeviceMemory {
    static IODeviceMemory *withRange(uint32_t pa,unsigned bytes) {
        assert(!held && !(pa%4096) && bytes==4096);
        auto it=reg.lower_bound(pa);
        assert(it!=reg.end() && it->first-pa<bytes);
        active=pa;
        static IODeviceMemory dev;
        return pa==missing ? nullptr:&dev;
    }
    IOMemoryMap *map(unsigned flags) {
        assert(flags==(kIOMapAnywhere|kIOMapInhibitCache|kIOMapReadOnly));
        static IOMemoryMap mapping;
        ++opened;held=true;return &mapping;
    }
    void release(){}
};
extern "C" bool yoga_safe_mmio_rd32(const volatile uint32_t *p,uint32_t *v,uint64_t *) {
    const uintptr_t addr=reinterpret_cast<uintptr_t>(p);
    assert(held && addr>=active && addr-active<4096);
    assert(reg.count(addr) && seen.insert(addr).second);
    if(addr==fault)return false;
    *v=reg.at(addr); return true;
}
extern "C" void dell_bootlog_row(const char *s,unsigned n) {
    assert(!held && *s=='\n' && s[n-1]=='\n');
    records.append(s,n);
}
#include "ThenaWlanFixture.inc"
static void run() {
    records.clear();seen.clear();opened=closed=0;
    dell_wifi_observe();
    assert(!held && opened==closed);
}
int main(){
    // Pinned board layout, independent from the production constant table.
    for(unsigned i:{214u,117u,116u,146u,147u,148u}){
        const auto p=0xf100000u+i*4096;
        reg[p]=(i==147 ? 4u : i==148 ? 0u : 512u);
        reg[p+4]=(i==116 || i==146 ? 0u:3u);
    }
    reg[0x16b008]=1u<<16;reg[0x16c004]=1u<<15;
    for(unsigned offset:{0x6b01cu,0x6b028u,0x6b034u,0x6b038u,0x6b044u,0x6b018u,
                         0x10014u,0x1002cu,0x6b050u,0x6b054u})
        reg[0x100000+offset]=(offset==0x6b044u?1u<<31:0);
    reg[0x152008]=0x7f;reg[0x152028]=1u<<22;reg[0x152000]=1u<<22;reg[0x152010]=0;
    run();
    assert(seen.size()==reg.size());
    assert(records.find("rail=out1 wlan=out1 bt=out0 perst_n=out0 clkreq_n=clk1 wake_n=in1")!=std::string::npos);
    assert(records.find("rc=up phy=down cbcr=3ff off=10 votes=3ff voted=1ff")!=std::string::npos);
    missing=0x152000;fault=0x16b008;
    run();
    assert(records.find("rc=unknown phy=down")!=std::string::npos);
    assert(records.find("votes=0 voted=0")!=std::string::npos);
    assert(!seen.count(0x16b01c));
    missing=0;fault=0;
    reg[0x16b008]=0;reg[0x16c004]=3u<<15;
    run();
    assert(records.find("rc=neither phy=both")!=std::string::npos);
    for(const auto &entry:reg) {
        missing=entry.first&~4095u;
        run();
        missing=0;fault=entry.first;
        run();
        fault=0;
    }
    std::puts("PASS Thena read-only WLAN pins, GCC power/clock snapshots, fault containment and mapping release");
}
