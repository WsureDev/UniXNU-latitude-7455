// SPDX-License-Identifier: MIT
#include "DellWifi.h"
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
    // One TLMM page per pin, one CFG page per domain, and at most one
    // CBCR and one vote page per branch. A failed page is never retried.
    uint32_t rejected[ThenaWifi::PinCount+ThenaWifi::DomainCount+2*ThenaWifi::ClockCount]={};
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
    bool read(uint32_t address,uint32_t &value) {
        const uint32_t base=address&~(pageSize-1);
        if(address%sizeof(uint32_t))return false;
        for(unsigned j=0;j<failures;++j)if(rejected[j]==base)return false;
        if(page!=base) {
            close();
            page=base;
            IODeviceMemory *dev=IODeviceMemory::withRange(base,pageSize);
            if(!dev)return reject();
            mapping=dev->map(kIOMapAnywhere|kIOMapInhibitCache|kIOMapReadOnly);
            dev->release();
            if(!mapping || mapping->getPhysicalAddress()!=base ||
               mapping->getLength()!=pageSize || !mapping->getVirtualAddress())return reject();
        }
        if(!mapping)return false;
        const auto *p=reinterpret_cast<const volatile uint32_t *>(
            mapping->getVirtualAddress()+address-base);
        uint64_t syndrome=0;
        if(yoga_safe_mmio_rd32(p,&value,&syndrome))return true;
        return reject();
    }
};
}

// Once after the thermal monitor starts, before the normal desktop workload.
// No worker, radio power transition, PCI access or dependency on en0.
extern "C" void dell_wifi_observe(void);
extern "C" void dell_wifi_observe(void) {
    using namespace ThenaWifi;
    BoardReader reader;
    const auto s=observe(reader);
    reader.close();
    constexpr char pinsFmt[]="\nThena WLAN pins rail=%s wlan=%s bt=%s perst_n=%s clkreq_n=%s wake_n=%s\n";
    constexpr char clockFmt[]="\nThena WLAN pcie4 rc=%s phy=%s cbcr=%x off=%x votes=%x voted=%x\n";
    // Longest pin label and full hexadecimal width of the register masks.
    char row[sizeof(pinsFmt)+PinCount*sizeof("alternate") + sizeof(clockFmt)+
             DomainCount*sizeof("unknown")+4*2*sizeof(uint32_t)];
    int n=snprintf(row,sizeof(row),pinsFmt,s.pin[Rail],s.pin[Wlan],s.pin[Bt],
                   s.pin[PerstN],s.pin[ClkreqN],s.pin[WakeN]);
    if(n>0 && unsigned(n)<sizeof(row))dell_bootlog_row(row,unsigned(n));
    n=snprintf(row,sizeof(row),clockFmt,s.domain[Controller],s.domain[Phy],
               s.cbcrValid,s.off,s.voteValid,s.voted);
    if(n>0 && unsigned(n)<sizeof(row))dell_bootlog_row(row,unsigned(n));
}
