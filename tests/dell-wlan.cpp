// SPDX-License-Identifier: MIT
// Exercise the actual board reader in memory. An unexpected access fails
// even if its value is unused. All PCIe registers are synthetic.
#include "DellWifi.h"
#include <cassert>
#include <cstdio>
#include <map>
#include <set>
#include <string>
using namespace ThenaWifi;

static std::map<uint32_t,uint32_t> reg;
static std::set<uint32_t> seen,pages;
static std::string records;
static uint32_t active,missing,fault,shortMap;
static bool held,dropLink;
static unsigned links;
constexpr uint32_t root=0x7c000000,windows=0x7c001000,endpoint=0x7c100000;
constexpr uint32_t wrapper=0x01c08000;
static unsigned opened,closed;
constexpr unsigned kIOMapAnywhere=1, kIOMapInhibitCache=2, kIOMapReadOnly=4;
struct IOMemoryMap {
    uint64_t getPhysicalAddress(){return active;}
    uint64_t getLength(){return active==shortMap ? 4092:4096;}
    uintptr_t getVirtualAddress(){return active;}
    void release(){assert(held);held=false;++closed;}
};
struct IODeviceMemory {
    static IODeviceMemory *withRange(uint32_t pa,unsigned bytes) {
        assert(!held && !(pa%4096) && bytes==4096);
        pages.insert(pa);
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
    assert(reg.count(addr));
    const bool first=seen.insert(addr).second;
    if(addr==root+0x80) {
        assert(++links<=2); // First link observation and the pre-CFG0 check.
        if(!first && dropLink) {*v=0;return true;}
    } else assert(first);
    if(addr==fault)return false;
    *v=reg.at(addr); return true;
}
extern "C" bool yoga_safe_mmio_wr32(volatile uint32_t *,uint32_t,uint64_t *) {
    assert(false && "observation fixtures must never reach a PCI write");return false;
}
extern "C" void dell_bootlog_row(const char *s,unsigned n) {
    assert(!held && n<=512 && *s=='\n' && s[n-1]=='\n');
    records.append(s,n);
}
#include "ThenaWlanFixture.inc"
static void run() {
    records.clear();seen.clear();pages.clear();opened=closed=links=0;
    dell_wifi_observe();
    assert(!held && opened==closed);
    for(const auto page:pages)if(page>=root)
        assert(page==root || page==windows || page==endpoint); // No BAR mappings.
}
static void has(const char *expected) {
    if(records.find(expected)==std::string::npos)
        std::fprintf(stderr,"Missing %s in %s\n",expected,records.c_str());
    assert(records.find(expected)!=std::string::npos);
}
static void blocked(uint32_t addr,uint32_t value,const char *reason,uint32_t forbidden) {
    const uint32_t old=reg.at(addr);
    reg[addr]=value;run();
    has(reason);
    assert(!pages.count(forbidden) && records.find("enumerated=1")==std::string::npos);
    reg[addr]=old;
}
static void mockController() {
    // Start with the pin levels and GCC masks recorded in snapshot 5908.
    // BCR, HWCG, FSM, PARF, DBI and endpoint contents were not in that
    // snapshot. Deliberately put the CFG0 window in a non-Yoga slot.
    reg[0xf100000+146*4096+4]=3;
    reg[0xf100000+116*4096]=0;
    reg[0xf100000+147*4096+4]=0;
    reg[0x16b008]=reg[0x16c004]=1u<<16;
    reg[0x16b044]=0;
    reg[0x152008]=0x3f;reg[0x152028]=0;reg[0x152010]=1u<<27;
    reg[0x110014]=0x80000002;
    reg[wrapper+0x1b0]=0x100;
    reg[wrapper+0x350]=root;reg[wrapper+0x354]=0;
    reg[wrapper+0x634]=windows;reg[wrapper+0x638]=0;
    reg[wrapper+0x358]=0;reg[wrapper+0x35c]=0x80000000;

    reg[root]=0x011117cb;reg[root+4]=0x00100003;reg[root+0x18]=0x00010100;
    reg[root+0x20]=0x7df07c30;
    reg[root+0x34]=0x40;
    reg[root+0x40]=0x00007001;reg[root+0x44]=0;
    reg[root+0x70]=0x00420010;reg[root+0x80]=0xf0230048;
    reg[root+0x100]=0x00020001; // AER v2, end of list
    reg[root+0x104]=0x00100000;reg[root+0x110]=0;
    reg[root+0x820]=0x12000000;reg[root+0x824]=1;
    reg[root+0x828]=~0u;reg[root+0x82c]=~0u;reg[root+0x830]=0x80000001;
    for(uint32_t i=0;i<0x1000;i+=0x200)reg[windows+i+4]=0;
    const uint32_t region=windows+0xe00;
    reg[region]=4;reg[region+4]=0x80000000;
    reg[region+8]=endpoint;reg[region+12]=0;reg[region+16]=endpoint+0xfffff;
    reg[region+20]=0x01000000;reg[region+24]=0;

    reg[endpoint]=0x110717cb;reg[endpoint+4]=0x00100006;
    reg[endpoint+0x10]=0x7c400004;reg[endpoint+0x14]=0;
    reg[endpoint+0x2c]=0xe0ee105b;reg[endpoint+0x34]=0x40;
    reg[endpoint+0x40]=0x00005001;reg[endpoint+0x44]=0;
    reg[endpoint+0x50]=0x01bb7005;
    reg[endpoint+0x70]=0x00020010;reg[endpoint+0x80]=0x00230000;
    reg[endpoint+0x100]=0x18010003; // Follow only headers, skip serial payload.
    reg[endpoint+0x180]=0x00020001;reg[endpoint+0x184]=0;reg[endpoint+0x190]=1;
}
static void testMemRoutes() {
    const auto saved=reg;
    // Reproduce the 6581 CFG0 slot, BAR and command words. The new
    // bridge, MSI and iMSI fields are deliberately synthetic.
    for(unsigned i:{0u,4u,8u,12u,16u,20u,24u})reg[windows+0x400+i]=reg.at(windows+0xe00+i);
    reg[windows+0xe04]=0;
    reg[endpoint+4]=0x00100000;
    reg[endpoint+0x50]=0x000a7005;
    // Even a disabled slot containing stale control bits must not be
    // classified as MEM. It has no readable base/limit/target fixture.
    reg[windows+4]=0x10000000;
    run();has("atu ob=0 disabled=1 ctrl2=10000000");
    has("atu enabled=4 disabled=fb mem=0 bar=unmapped bar_hits=0 upstream=unmapped upstream_hits=0");
    has("ep msi_ctrl=a enable=0 mmc=5 mme=0 addr64=0 maskbit=0");
    has("mem bar_match=1 bar_route=0 upstream_route=0 rp_mse=1 ep_mse=0");
    has("enumerated=1 rp_bme=0 ep_bme=0 read_only=1");
    assert(!seen.count(windows) && !seen.count(windows+0xe00));
    const uint32_t ob=windows+0x600,other=windows+0xc00;
    auto mem=[](uint32_t slot,uint32_t start,uint32_t last) {
        reg[slot]=0;reg[slot+4]=0x80000000;
        reg[slot+8]=reg[slot+20]=start;reg[slot+12]=reg[slot+24]=0;
        reg[slot+16]=last;
    };
    mem(ob,0x7c300000,0x7dffffff);run();
    has("atu enabled=c disabled=f3 mem=8 bar=identity bar_hits=8 upstream=identity upstream_hits=8");
    has("mem bar_match=1 bar_route=1 upstream_route=1 rp_mse=1 ep_mse=0");
    reg[endpoint+4]=0x00100002;reg[root+4]=0x00100001;run();
    has("mem bar_match=1 bar_route=1 upstream_route=1 rp_mse=0 ep_mse=1");
    // Do not silently treat an I/O, 32-bit, prefetchable, relocated or
    // above-4GiB BAR as the exact 6581 assignment.
    for(uint32_t low:{0x7c400001u,0x7c400000u,0x7c40000cu,0x7c600004u}) {
        reg[endpoint+0x10]=low;run();has("mem bar_match=0 bar_route=0 upstream_route=1");
    }
    reg[endpoint+0x10]=0x7c400004;reg[endpoint+0x14]=1;run();has("mem bar_match=0 bar_route=0");
    reg[endpoint+0x14]=0;
    reg[root+0x20]=0x7c507c40;run();
    has("rp mem=7c507c40 base=7c400000 limit=7c5fffff state=open bar=1 upstream=0");
    has("mem bar_match=1 bar_route=1 upstream_route=0");
    reg[root+0x20]=0x7c407c40;run();has("state=open bar=0 upstream=0");
    reg[root+0x20]=0x0000fff0;run();has("state=disabled bar=0 upstream=0");
    reg[root+0x20]=0x7df07c31;run();has("state=reserved bar=0 upstream=0");
    has("mem bar_match=1 bar_route=0 upstream_route=0");
    reg[root+0x20]=0x7df07c30;
    mem(ob,0x7c400000,0x7c5fffff);run();
    has("bar=identity bar_hits=8 upstream=partial");has("mem bar_match=1 bar_route=1 upstream_route=0");
    reg[ob+16]=0x7c5ffffe;run();has("bar=partial");has("mem bar_match=1 bar_route=0");
    mem(ob,0x7c400001,0x7c5fffff);run();has("bar=partial");
    mem(ob,0x7c400000,0x7c3fffff);run();has("bar=malformed");
    mem(ob,0x7c300000,0x7dffffff);
    reg[ob+20]=0x7c400000;run();has("bar=translated");
    reg[ob+20]=0x7c300000;reg[ob+24]=1;run();has("bar=translated");
    reg[ob+12]=1;run();has("bar=unmapped"); // Entirely above the CPU range.
    reg[ob+12]=reg[ob+24]=0;
    reg[ob]=2;run();has("mem=0 bar=type");
    reg[ob]=0;reg[ob+4]=0x90000000;run();has("bar=attributes");
    reg[ob+4]=0x80000000;reg[ob]=1u<<13;
    reg[ob+16]=0;reg[ob+32]=1;run();
    has("ob=3 limit_hi=1");has("bar=identity bar_hits=8 upstream=identity");
    mem(ob,0x7c300000,0x7dffffff);
    mem(other,0x7c600000,0x7c6fffff);run();
    has("bar=identity bar_hits=8 upstream=overlap upstream_hits=48");
    mem(other,0x7c500000,0x7c5fffff);reg[other]=2;run();
    has("bar=overlap bar_hits=48 upstream=overlap upstream_hits=48");
    has("mem bar_match=1 bar_route=0 upstream_route=0");
    mem(other,0x7c300000,0x7dffffff);run();has("bar=overlap");
    reg[other+4]=0;run();has("bar=identity");assert(!seen.count(other));
    // The MSI control dword comes from the linked capability, not a
    // fixed offset inherited from the other machine.
    reg[endpoint+0x40]=0x00006001;reg[endpoint+0x60]=0x01097005;
    run();has("ep msi_ctrl=109 enable=1 mmc=4 mme=0 addr64=0 maskbit=1");
    assert(!seen.count(endpoint+0x50));
    reg[endpoint+0x60]=0x01095005;run();has("stop=ep reason=msi-cap");
    reg[endpoint+0x40]=0x00007001;run();has("dstate=D0 msi=0");
    assert(records.find("ep msi_ctrl=")==std::string::npos);
    reg=saved;
}
static void testPcie() {
    mockController();run();
    assert(seen.size()==reg.size() && links==2);
    has("rail=out1 wlan=out1 bt=in0 perst_n=out1 clkreq_n=clk0 wake_n=in1");
    has("rc=up phy=up cbcr=3ff off=40 votes=3ff voted=33f");
    has("rp id=11117cb cmd=3 bme=0 buses=10100");
    has("rp pcie=70 lnksta=f023 gen=3 width=2");
    has("rp aer=100 ue=100000 ce=0");
    has("rp mem=7df07c30 base=7c300000 limit=7dffffff state=open bar=1 upstream=1");
    has("rp imsi addr=1:12000000 en0=ffffffff mask0=ffffffff status0=80000001");
    has("atu ob=7 ctrl1=4 ctrl2=80000000");
    has("ep id=110717cb sub=e0ee105b cmd=6 bme=1 bar0=7c400004 bar1=0");
    has("ep pcie=70 lnksta=23 gen=3 width=2 pm=40 dstate=D0 msi=50");
    has("ep msi_ctrl=1bb enable=1 mmc=5 mme=3 addr64=1 maskbit=1");
    has("ep aer=180 ue=0 ce=1");
    has("enumerated=1 rp_bme=0 ep_bme=1 read_only=1");
    testMemRoutes();
    blocked(0x16b008,0,"controller-not-up",wrapper);
    blocked(0x16c004,1u<<15,"phy-not-up",wrapper);
    blocked(0x16b000,1,"controller-reset",wrapper);
    blocked(0x16b034,~0u,"clock-unreadable",wrapper);
    blocked(0x16b038,1u<<31,"clock-off",wrapper);
    blocked(0x11002c,1u<<31,"clock-off",wrapper);
    // NorthSf alone cannot establish the state of either local AXI clock.
    reg[0x110014]=1u<<31;run();has("enumerated=1");has("north_sf=80000000");
    reg[0x110014]=0x80000002;
    blocked(0x11002c,0x80000002,"clock-off",wrapper); // HWCG but no AP vote.
    reg[0x16b01c]=0x80000002;run();has("enumerated=1"); // HWCG after vote.
    reg[0x16b01c]=0;
    blocked(0x16b01c,1u<<31,"clock-off",root);
    blocked(0x16b028,1u<<31,"clock-off",root);
    blocked(wrapper+0x350,0,"dbi-route",root);
    blocked(wrapper+0x638,1,"atu-route",windows);has("rp aer=100");
    blocked(wrapper+0x1b0,0,"ltssm-disabled",windows);has("rp id=11117cb cmd=3");
    // Qualcomm's default PARF mirror (16 MiB), and malformed aliases.
    reg[wrapper+0x350]=0;reg[wrapper+0x634]=0x1000;
    reg[wrapper+0x358]=0x1000000;reg[wrapper+0x35c]=0;
    run();has("dbi=0:0 atu=0:1000 space=0:1000000");has("enumerated=1");
    blocked(wrapper+0x358,0x1000001,"dbi-route",root);
    blocked(wrapper+0x358,0x10000000,"dbi-route",root);
    blocked(wrapper+0x358,0x100000,"cfg-alias",windows);
    blocked(wrapper+0x634,0x2000,"atu-route",windows);
    blocked(wrapper+0x354,1,"dbi-route",root);
    blocked(wrapper+0x350,0x1000,"dbi-route",root);
    blocked(root,~0u,"all-ones",windows);
    blocked(root,0x123417cb,"root-id",windows);
    blocked(root+4,3,"cap-list-absent",windows);
    blocked(root+4,0x0010ffff,"reason=command",windows);
    blocked(root+0x40,0x00004001,"cap-pointer",windows);
    blocked(root+0x34,0x41,"cap-pointer",windows);
    blocked(root+0x70,0x00020010,"pcie-type",windows);
    blocked(root+0x100,0x10010003,"ext-pointer",windows);
    blocked(root+0x100,0xf4010003,"ext-pointer",windows); // ELBI excluded.
    blocked(root+0x18,0x00020200,"bus-routing",windows);
    blocked(root+0x80,0x00230048,"link-down",windows);
    blocked(root+0x80,0x28230048,"link-training",windows);
    blocked(root+0x80,0x20000048,"link-invalid",windows);
    blocked(0xf100000+146*4096+4,0,"pins-not-high",windows);
    blocked(0x16b044,1u<<31,"clock-off",windows);
    const auto region=windows+0xe00;
    blocked(region+4,0,"cfg-unmapped",endpoint);
    blocked(region+4,0x90000000,"cfg-type",endpoint);
    blocked(region,5,"cfg-type",endpoint);
    blocked(region+16,endpoint+4094,"cfg-partial",endpoint);
    blocked(region+20,0x01010000,"cfg-target",endpoint);
    blocked(region+24,1,"cfg-target",endpoint);
    reg[region+16]=~0u;run();has("enumerated=1");
    reg[region+16]=endpoint+0xfffff;
    // A second active window spanning the 4 GiB boundary also covers CFG0.
    // Its low limit alone looks too small, but the high dword proves overlap.
    reg[windows]=1u<<13;reg[windows+4]=0x80000000;
    reg[windows+8]=0;reg[windows+12]=0;reg[windows+16]=0x1000;
    reg[windows+20]=0;reg[windows+24]=0;reg[windows+32]=1;
    run();has("ob=0 limit_hi=1");has("cfg-type");assert(!pages.count(endpoint));
    reg[windows]=4;reg[windows+8]=endpoint;reg[windows+16]=endpoint+4095;
    reg[windows+20]=0x01000000;
    run();has("cfg-overlap");assert(!pages.count(endpoint));
    reg[windows+4]=0;
    for(unsigned i:{0u,8u,12u,16u,20u,24u,32u})reg.erase(windows+i);
    dropLink=true;run();dropLink=false;
    assert(links==2 && !pages.count(endpoint));has("stop=ep reason=link-down");
    reg[endpoint]=0x110617cb;run();has("endpoint-id");assert(!seen.count(endpoint+4));
    reg[endpoint]=0x110717cb;reg[endpoint+0x2c]=0xe0ef105b;run();
    has("reason=subsystem");assert(!seen.count(endpoint+4));
    reg[endpoint+0x2c]=0xe0ee105b;
    reg[endpoint+4]=0x0010ffff;run();has("stop=ep reason=command");
    assert(!seen.count(endpoint+0x10));
    reg[endpoint+4]=0x00100006;
    reg[endpoint+0x100]=0xffd10003;run();has("stop=ep reason=ext-pointer");
    assert(!seen.count(endpoint+0x180));
    reg[endpoint+0x100]=0x18010003;
    for(const auto &entry:reg)if(entry.first>=root ||
                                 (entry.first>=wrapper && entry.first<wrapper+4096)) {
        fault=entry.first;run();fault=0;
        has("reason=mmio");
        assert(records.find("enumerated=1")==std::string::npos);
        if(entry.first<endpoint)assert(!pages.count(endpoint));
    }
    for(uint32_t page:{wrapper,root,windows,endpoint}) {
        missing=page;run();missing=0;has("reason=mmio");
        shortMap=page;run();shortMap=0;has("reason=mmio");
    }
    reg[0x11002c]=0xa0000000; // NoC FSM ON, CLK_OFF, HWCG off.
    reg[root+4]=0x00100007;reg[endpoint+4]=0x00100000;
    reg[root+0x100]=0;reg[endpoint+0x44]=3;
    run();has("rp aer=absent");has("dstate=D3");
    has("enumerated=1 rp_bme=1 ep_bme=0 read_only=1");
}
static void testReport() {
    assert(!thena_probe_wlan());
    {
        BoardReader reader;
        reader.row("\nThena WLAN capture=first\n");
        failReportAllocation=true;
        reader.row("\nThena WLAN capture=second\n");
        failReportAllocation=false;
        reader.report.publish();
        assert(!thena_probe_wlan());
        has("capture=unavailable");
    }
    records.clear();
    BoardReader reader;
    const std::string prefix="\nThena WLAN capture=";
    const std::string fit(Thena::Safety::bootRowBytes-prefix.size()-1,'a');
    const std::string longer=fit+"b";
    reader.row("\nThena WLAN capture=%s\n",fit.c_str());
    assert(records==prefix+fit+"\n");
    reader.row("\nThena WLAN capture=%s\n",longer.c_str());
    has("capture=oversize-row-see-sysctl");
    assert(!thena_probe_wlan());
    reader.report.publish();
    const auto *saved=thena_probe_wlan();
    assert(saved && saved==prefix.substr(1)+fit+"\n"+prefix.substr(1)+longer+"\n");
    BoardReader second;
    second.row("\nThena WLAN capture=another\n");
    second.report.publish();
    assert(thena_probe_wlan()==saved);
    records.clear();
}

int main(){
    testReport();
    // Pinned board layout, independent from the production constant table.
    for(unsigned i:{214u,117u,116u,146u,147u,148u}){
        const auto p=0xf100000u+i*4096;
        reg[p]=(i==147 ? 4u : i==148 ? 0u : 512u);
        reg[p+4]=(i==116 || i==146 ? 0u:3u);
    }
    reg[0x16b000]=0;reg[0x16b008]=1u<<16;reg[0x16c004]=1u<<15;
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
    testPcie();
    std::puts("PASS Thena read-only WLAN gates, PCIe4 CFG/MEM, bridge, MSI/iMSI, AER and mapping release");
}
