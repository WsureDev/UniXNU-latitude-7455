// SPDX-License-Identifier: MIT
#include "DellPcieWifi.h"
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOLib.h>

extern "C" bool yoga_safe_mmio_rd32(const volatile uint32_t *,uint32_t *,uint64_t *);
extern "C" void dell_bootlog_row(const char *,unsigned);

namespace {
struct BoardReader {
    // This port uses 4 KiB pages. Keep just the currently sampled page.
    static constexpr uint32_t pageSize=4096;
    IOMemoryMap *mapping=nullptr;
    uint32_t page=0;
    // One TLMM page per pin, one CFG page per domain (also covers BCR),
    // at most one CBCR and one vote page per branch. The controller pass
    // stops on its first failure. A failed page is never retried.
    uint32_t rejected[ThenaWifi::PinCount+ThenaWifi::DomainCount+2*ThenaWifi::ClockCount+1]={};
    unsigned failures=0;
    bool reject() {
        rejected[failures++]=page;
        close();
        return false;
    }
    void close() {
        if(mapping)mapping->release();
        mapping=nullptr;
    }
    template<class... Args> void row(const char *format,Args... args) {
        close();
        // YogaBootLog.cpp dell_bootlog_row accepts complete rows up to 512 bytes.
        char line[512];
        const int n=snprintf(line,sizeof(line),format,args...);
        if(n>0 && unsigned(n)<sizeof(line))dell_bootlog_row(line,unsigned(n));
    }
    bool read(uint32_t address,uint32_t &value) {
        const uint32_t base=address&~(pageSize-1);
        if(address%sizeof(uint32_t))return false;
        for(unsigned j=0;j<failures;++j)if(rejected[j]==base)return false;
        if(!mapping || page!=base) {
            close();
            page=base;
            IODeviceMemory *dev=IODeviceMemory::withRange(base,pageSize);
            if(!dev)return reject();
            mapping=dev->map(kIOMapAnywhere|kIOMapInhibitCache|kIOMapReadOnly);
            dev->release();
            if(!mapping || mapping->getPhysicalAddress()!=base ||
               mapping->getLength()!=pageSize || !mapping->getVirtualAddress())return reject();
        }
        const auto *p=reinterpret_cast<const volatile uint32_t *>(
            mapping->getVirtualAddress()+address-base);
        uint64_t syndrome=0;
        if(yoga_safe_mmio_rd32(p,&value,&syndrome))return true;
        return reject();
    }
};
}

// Once after the thermal monitor starts, before the normal desktop workload.
// No worker, radio power transition, configuration write or dependency on en0.
extern "C" void dell_wifi_observe(void);
extern "C" void dell_wifi_observe(void) {
    using namespace ThenaWifi;
    BoardReader reader;
    const auto s=observe(reader);
    reader.row("\nThena WLAN pins rail=%s wlan=%s bt=%s perst_n=%s clkreq_n=%s wake_n=%s\n",
               s.pin[Rail],s.pin[Wlan],s.pin[Bt],s.pin[PerstN],s.pin[ClkreqN],s.pin[WakeN]);
    reader.row("\nThena WLAN pcie4 rc=%s phy=%s cbcr=%x off=%x votes=%x voted=%x\n",
               s.domain[Controller],s.domain[Phy],s.cbcrValid,s.off,s.voteValid,s.voted);
    reader.row("\nThena WLAN fabric reset_valid=%u reset=%x hwcg=%x fsm=%x north_sf=%x\n",
               unsigned(s.resetValid),s.reset,s.hwcg,s.fsmOn,s.northSf);
    Pcie::Observer<BoardReader> observer{reader};
    observer.inspect(s);
    reader.close();
}
