// SPDX-License-Identifier: MIT
#include "DellWifiBar.h"
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include "DellWifiMemory.h"
#include "DellSafety.h"
#ifdef KERNEL
#include "ThenaProbe.inc"
#endif

extern "C" bool yoga_safe_mmio_rd32(const volatile uint32_t *,uint32_t *,uint64_t *);
extern "C" bool yoga_safe_mmio_wr32(volatile uint32_t *,uint32_t,uint64_t *);
extern "C" void dell_bootlog_row(const char *,unsigned);

namespace {
// One boot observation, not a trace of the console. Publish only after
// releasing mappings and finishing the allocator checks. A sysctl reader
// sees either no observation or one immutable, NUL-terminated snapshot.
const char *publishedWlan=nullptr;
struct WifiReport {
    char *text=nullptr;
    size_t used=0;
    bool failed=false;
    ~WifiReport() { if(text)IOFreeData(text,used+1); }
    void append(const char *row,size_t bytes) {
        if(failed)return;
        // Each complete row begins and ends with LF. Omit the first LF.
        size_t size;
        if(!bytes || __builtin_add_overflow(used,bytes,&size)) {failed=true;return;}
        char *next=static_cast<char *>(IOMallocData(size));
        if(!next) {failed=true;return;}
        if(text) {
            memcpy(next,text,used);
            IOFreeData(text,used+1);
        }
        memcpy(next+used,row+1,bytes-1);
        used=size-1;
        next[used]='\0';
        text=next;
    }
    void publish() {
        const char *empty=nullptr;
        if(failed || !text) {
            constexpr char error[]="\nThena WLAN capture=unavailable\n";
            dell_bootlog_row(error,sizeof(error)-1);
        } else if(__atomic_compare_exchange_n(&publishedWlan,&empty,text,false,
                                             __ATOMIC_RELEASE,__ATOMIC_RELAXED)) {
            text=nullptr; // owned by publishedWlan for the rest of this boot
        }
    }
};

struct BoardReader {
    WifiReport report;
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
    void record(const char *line,size_t n) {
        if(n<=Thena::Safety::bootRowBytes)dell_bootlog_row(line,unsigned(n));
        else {
            constexpr char note[]="\nThena WLAN capture=oversize-row-see-sysctl\n";
            dell_bootlog_row(note,sizeof(note)-1);
        }
        report.append(line,n);
    }
    template<size_t N> void row(const char (&line)[N]) {
        close();
        record(line,N-1);
    }
    template<class First,class... Args> void row(const char *format,First first,Args... args) {
        close();
        char line[Thena::Safety::bootRowBytes+1];
        const int n=snprintf(line,sizeof(line),format,first,args...);
        if(n<=0) {report.failed=true;return;}
        if(unsigned(n)<sizeof(line)) {record(line,unsigned(n));return;}
        const size_t bytes=size_t(n)+1;
        char *whole=static_cast<char *>(IOMallocData(bytes));
        if(!whole) {report.failed=true;return;}
        if(snprintf(whole,bytes,format,first,args...)==n)record(whole,unsigned(n));
        else report.failed=true;
        IOFreeData(whole,bytes);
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

// Keep independent mappings alive throughout the reversible transaction,
// including error cleanup. The observation-only reader rejects a failed
// page permanently and cannot be used for a write followed by recovery.
struct ControlPage {
    IOMemoryMap *mapping=nullptr;
    volatile uint32_t *words=nullptr;
    ~ControlPage(){if(mapping)mapping->release();}
    bool open(uint32_t pa,bool writable) {
        const auto bytes=BoardReader::pageSize;
        IODeviceMemory *dev=IODeviceMemory::withRange(pa,bytes);
        if(!dev)return false;
        auto flags=kIOMapAnywhere|kIOMapInhibitCache;
        if(!writable)flags|=kIOMapReadOnly;
        mapping=dev->map(flags);
        dev->release();
        if(!mapping || mapping->getLength()!=bytes || mapping->getPhysicalAddress()!=pa)return false;
        words=reinterpret_cast<volatile uint32_t *>(mapping->getVirtualAddress());
        return words!=nullptr;
    }
};

struct BarPages {
    ControlPage root,decoder,endpoint,control;
    bool ownDecoder=false,ownCommand=false;
    bool open(bool borrow,bool change) {
        using namespace ThenaWifi::Pcie;
        static_assert(BoardReader::pageSize==W3::page,"single register page");
        ownDecoder=borrow;
        ownCommand=change;
        return root.open(dbi,false) && decoder.open(atu,borrow) &&
               endpoint.open(cfg,change) && control.open(W3::first,false);
    }
    bool read(uint32_t address,uint32_t &value) {
        using namespace ThenaWifi::Pcie;
        const uint32_t offset=address%W3::page;
        if(offset%sizeof(value))return false;
        const uint32_t base=address-offset;
        const auto *p=base==dbi ? root.words : base==atu ? decoder.words :
                      base==cfg ? endpoint.words : base==W3::first ? control.words : nullptr;
        uint64_t esr=0;
        return p && yoga_safe_mmio_rd32(p+offset/sizeof(value),&value,&esr);
    }
    bool write(uint32_t address,uint32_t value) {
        using namespace ThenaWifi::Pcie;
        volatile uint32_t *p=nullptr;
        if(ownCommand && address==cfg+command && !(value&~memoryEnable))
            p=endpoint.words+command/sizeof(value);
        if(ownDecoder) {
            if(address==W3::ob+ctrl2 && !(value&~enable))
                p=decoder.words+(address-atu)/sizeof(value);
            for(auto offset:W3::fields)if(address==W3::ob+offset)
                p=decoder.words+(address-atu)/sizeof(value);
        }
        uint64_t esr=0;
        return p && yoga_safe_mmio_wr32(p,value,&esr);
    }
};
}

extern "C" const char *thena_probe_wlan(void);
extern "C" const char *thena_probe_wlan(void) {
    return __atomic_load_n(&publishedWlan,__ATOMIC_ACQUIRE);
}

// Once after the thermal monitor starts, before the normal desktop workload.
// No worker, radio power transition, bus mastering or dependency on en0.
extern "C" void dell_wifi_observe(void);
extern "C" void dell_wifi_observe(void) {
    using namespace ThenaWifi;
#ifdef KERNEL
    char stamp[sizeof("\nThena Probe revision=\n")+sizeof(thena_build)];
    const int length=snprintf(stamp,sizeof(stamp),"\nThena Probe revision=%s\n",thena_probe_revision());
    if(length>0 && unsigned(length)<sizeof(stamp))dell_bootlog_row(stamp,unsigned(length));
#endif
    BoardReader reader;
    const auto s=observe(reader);
    reader.row("\nThena WLAN pins rail=%s wlan=%s bt=%s perst_n=%s clkreq_n=%s wake_n=%s\n",
               s.pin[Rail],s.pin[Wlan],s.pin[Bt],s.pin[PerstN],s.pin[ClkreqN],s.pin[WakeN]);
    reader.row("\nThena WLAN pcie4 rc=%s phy=%s cbcr=%x off=%x votes=%x voted=%x\n",
               s.domain[Controller],s.domain[Phy],s.cbcrValid,s.off,s.voteValid,s.voted);
    reader.row("\nThena WLAN fabric reset_valid=%u reset=%x hwcg=%x fsm=%x north_sf=%x\n",
               unsigned(s.resetValid),s.reset,s.hwcg,s.fsmOn,s.northSf);
    Pcie::Observer<BoardReader> observer{reader};
    Pcie::Handoff handoff{};
    const bool found=observer.inspect(s,handoff);
    reader.close();
    if(found) {
        Pcie::W3::Result result;
        {
            BarPages pages;
            Pcie::W3::Transaction<BarPages> transaction{pages,handoff,result};
            transaction.run();
        }
        result.report(reader);
    }
#ifdef KERNEL
    Memory::observe(reader,BoardReader::pageSize);
    if(found)Memory::checkAllocation(reader,BoardReader::pageSize);
#endif
    reader.report.publish();
}
