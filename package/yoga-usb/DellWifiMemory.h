// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

#ifdef KERNEL
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <kern/task.h>
#include <libkern/c++/OSData.h>
#include <mach/vm_param.h>
#include <mach/vm_types.h>

// XNU 12377, window-outside-memory-adoption.patch and arm/pmap/pmap.c.
// vm_first_phys == gPhysBase. Below it pmap_valid_page() reads the bitmap
// of pages adopted by XNU. It does not load from the physical page.
extern unsigned long gPhysBase;
extern uint64_t gDramBase, gDramSize;
extern "C" {
boolean_t pmap_valid_page(ppnum_t);
addr64_t kvtophys(vm_offset_t);
extern ppnum_t pmap_first_pnum, vm_pages_first_pnum;
extern uint32_t ml_outside_memory_pages, ml_outside_memory_refused;
}
#endif

namespace ThenaWifi {
namespace Memory {
// The DMA32 boundary is exclusive. Addresses and sizes in DarwinBoot's
// ADT are little-endian u64, possibly only four-byte aligned.
constexpr uint64_t dma32End=uint64_t(1)<<32;
struct Range { uint64_t base,size; };
struct Table {
    const void *data;
    unsigned bytes;
    static constexpr unsigned pairBytes=2*sizeof(uint64_t);
    unsigned slots() const { return bytes/pairBytes; }
    Range at(unsigned i) const {
        const auto *p=static_cast<const uint8_t *>(data)+i*pairBytes;
        Range r;
        __builtin_memcpy(&r.base,p,sizeof(r.base));
        __builtin_memcpy(&r.size,p+sizeof(r.base),sizeof(r.size));
        return r;
    }
    // DarwinOutsideRangesEx emits ascending disjoint ranges and zeroes
    // spare slots. devicetree.py emits kept pairs in board-config order,
    // without padding. Reject ambiguous data before querying any page.
    bool validate(bool outside,unsigned pageBytes,unsigned &entries) const {
        if(bytes%pairBytes || (bytes && !data) || (outside && !bytes))return false;
        uint64_t end=0;
        entries=0;
        for(unsigned i=0;i<slots();++i) {
            const auto r=at(i);
            if(outside && !r.base && !r.size)continue;
            if(!r.size || r.size>~uint64_t(0)-r.base ||
               r.base%pageBytes || r.size%pageBytes)return false;
            if(outside && (i!=entries || r.base<end))return false;
            end=r.base+r.size;
            ++entries;
        }
        return true;
    }
    // Check the union of overlapping, possibly unordered kept records.
    // Return the next point where membership could change, so a long
    // span does not require a fresh table scan for each page.
    bool contains(uint64_t pa,uint64_t &next) const {
        bool inside=false;
        for(unsigned i=0;i<slots();++i) {
            const auto r=at(i);
            if(pa>=r.base+r.size)continue;
            if(pa>=r.base)inside=true;
            const auto boundary=pa<r.base ? r.base : r.base+r.size;
            if(boundary<next)next=boundary;
        }
        return inside;
    }
};

struct Geometry {
    uint64_t dramBase,dramBytes,physBase;
    unsigned pageBytes;
};
struct Runs {
    uint64_t pages=0,longest=0,base=0;
    uint64_t current=0,next=0;
    void add(uint64_t pa,unsigned pageBytes) {
        ++pages;
        current=(pa==next ? current : 0)+1;
        next=pa+pageBytes;
        if(current>longest) {
            longest=current;
            base=next-current*pageBytes;
        }
    }
};
struct Summary {
    const char *error=nullptr;
    unsigned outsideEntries=0,keptEntries=0;
    Runs listed,unkept,adopted,unmanaged;
    uint64_t kept=0,skipped=0,keptManaged=0;
};

// ml_adopt_outside_memory runs before IOKit. Its bitmap records VM
// ownership, never page availability. An unset bit can mean a protected
// region, a skipped tail after an abort, or adoption disabled altogether.
template<class Managed>
Summary audit(Table outside,Table kept,Geometry vm,Managed managed) {
    Summary s;
    const auto page=vm.pageBytes;
    if(!page || dma32End%page || !vm.dramBytes || vm.dramBytes>~uint64_t(0)-vm.dramBase)
        s.error="geometry";
    else if(!outside.data && !outside.bytes)s.error="outside-missing";
    else if(!outside.validate(true,page,s.outsideEntries))s.error="outside-format";
    else if(!kept.validate(false,page,s.keptEntries))s.error="kept-format";
    if(s.error)return s;

    for(unsigned i=0;i<s.outsideEntries;++i) {
        const auto r=outside.at(i);
        if(r.base>=dma32End)continue;
        const uint64_t end=r.base+r.size;
        const uint64_t lowEnd=end<dma32End ? end : dma32End;
        // arm_vm_outside_init tests the original pair before splitting at
        // kept ranges. A clipped fragment cannot qualify a rejected pair.
        const bool inSpan=r.base>=vm.dramBase && end<=vm.physBase &&
                          end-vm.dramBase<=vm.dramBytes;
        for(uint64_t pa=r.base;pa<lowEnd;) {
            uint64_t next=lowEnd;
            const bool reserved=kept.contains(pa,next);
            for(;pa<next;pa+=page) {
                s.listed.add(pa,page);
                const bool adopted=inSpan && managed(uint32_t(pa/page));
                if(reserved) {
                    ++s.kept;
                    if(adopted)++s.keptManaged;
                } else if(!inSpan) {
                    ++s.skipped;
                } else {
                    s.unkept.add(pa,page);
                    (adopted ? s.adopted : s.unmanaged).add(pa,page);
                }
            }
        }
    }
    return s;
}

template<class Reader>
void report(Reader &io,const Summary &s,Table outside,Geometry vm,
            unsigned allAdopted,unsigned allRefused) {
    if(s.error) {
        io.row("\nThena WLAN dma32 adt=%s reason=%s ownership=unknown read_only=1\n",
               !outside.data && !outside.bytes ? "missing":"invalid",s.error);
        return;
    }
    const auto number=[](uint64_t n){return static_cast<unsigned long long>(n);};
    // The loader can report only its largest runs. Full slots leave
    // completeness unknown. All counts and maxima are in XNU pages.
    io.row("\nThena WLAN dma32 adt=ok outside_entries=%u outside_slots=%u kept_entries=%u page_bytes=%u dram_base=%llx dram_bytes=%llx phys_base=%llx\n",
           s.outsideEntries,outside.slots(),s.keptEntries,vm.pageBytes,
           number(vm.dramBase),number(vm.dramBytes),number(vm.physBase));
    io.row("\nThena WLAN dma32 listed_pages=%llu kept_pages=%llu skipped_pages=%llu adopted_pages=%llu unmanaged_pages=%llu kept_managed=%llu\n",
           number(s.listed.pages),number(s.kept),number(s.skipped),number(s.adopted.pages),
           number(s.unmanaged.pages),number(s.keptManaged));
    io.row("\nThena WLAN dma32 listed_max=%llu listed_base=%llx unkept_max=%llu unkept_base=%llx adopted_max=%llu adopted_base=%llx unmanaged_max=%llu unmanaged_base=%llx\n",
           number(s.listed.longest),number(s.listed.base),number(s.unkept.longest),
           number(s.unkept.base),number(s.adopted.longest),number(s.adopted.base),
           number(s.unmanaged.longest),number(s.unmanaged.base));
    io.row("\nThena WLAN dma32 all_adopted=%u all_refused=%u ownership=unknown read_only=1\n",
           allAdopted,allRefused);
}

// Linux drivers/net/wireless/ath/ath12k/mhi.c:256-257 sets sbl_size and
// seg_len to SZ_512K. Test one such segment independently of a single
// VM page. This is a diagnostic request size, never a cap on allocations.
constexpr unsigned mhiSblBytes=512u*1024u;
struct PageChecks {
    unsigned pages=0,managed=0,radix=0,mapped=0;
    // Called with an intact wired descriptor, never with a raw ADT span.
    // Verify each virtual translation without reading the buffer contents
    // or disclosing any allocated address in the report.
    template<class View>
    void verify(View &view,uintptr_t va,uint64_t pa,unsigned size,unsigned page) {
        for(unsigned offset=0;offset<size;offset+=page) {
            ++pages;
            const auto pn=uint32_t((pa+offset)/page);
            if(view.valid(pn)) {
                ++managed;
                if(pn>=view.first && pn<view.array)++radix;
            }
            if(va && offset<=~uintptr_t(0)-va && view.translate(va+offset)==pa+offset)++mapped;
        }
    }
};
template<class ByteCount,class Reader,class View,class Allocate>
void probeAllocations(Reader &io,unsigned pageBytes,unsigned vmPageBytes,
                      unsigned mapperNone,View view,Allocate allocate) {
    if(vmPageBytes)io.row("\nThena WLAN lowmem pmap_first=%x array_first=%x max=%x\n",
        unsigned(view.first),unsigned(view.array),unsigned((dma32End-1)/vmPageBytes));
    const auto probe=[&](const char *purpose,unsigned requested) {
        ByteCount length=0;
        unsigned released=0;
        PageChecks check;
        const char *result="page-size";
        if(pageBytes && pageBytes==vmPageBytes && !(dma32End%pageBytes) && !(requested%pageBytes)) {
            // initWithPhysicalMask derives alignment from the low zero
            // bits and restores them to compute its inclusive maximum.
            const auto mask=(dma32End-1)&~(uint64_t(pageBytes)-1);
            auto *buffer=allocate(requested,mask);
            result="failed";
            if(buffer) {
                const uint64_t pa=buffer->getPhysicalSegment(0,&length,mapperNone);
                if(!pa || !length)result="no-segment";
                else if(length!=requested)result="length";
                else if(pa%pageBytes)result="alignment";
                else if(pa>=dma32End || length>dma32End-pa)result="range";
                else {
                    result="ok";
                    check.verify(view,reinterpret_cast<uintptr_t>(buffer->getBytesNoCopy()),
                                 pa,requested,pageBytes);
                }
                buffer->release();
                released=1;
            }
        }
        io.row("\nThena WLAN alloc32 purpose=%s requested_bytes=%u result=%s segment_bytes=%llu released=%u dma=0\n",
               purpose,requested,result,static_cast<unsigned long long>(length),released);
        io.row("\nThena WLAN lowmem purpose=%s pages=%u managed=%u radix=%u mapped=%u\n",
               purpose,check.pages,check.managed,check.radix,check.mapped);
    };
    probe("page",pageBytes);
    probe("mhi-sbl",mhiSblBytes);
}

#ifdef KERNEL
// Called after IORegistry initialization. Retain both properties through
// the audit. A missing kept table is normal, an unreadable one is not.
template<class Reader> void observe(Reader &io,unsigned pageBytes) {
    auto *chosen=IORegistryEntry::fromPath("/chosen",gIODTPlane);
    if(!chosen) {
        io.row("\nThena WLAN dma32 adt=missing reason=chosen ownership=unknown read_only=1\n");
        return;
    }
    auto *outsideObject=chosen->copyProperty("darwinboot-memory-outside");
    auto *keptObject=chosen->copyProperty("darwinboot-memory-outside-kept");
    chosen->release();
    auto *out=OSDynamicCast(OSData,outsideObject);
    auto *keep=OSDynamicCast(OSData,keptObject);
    if((outsideObject && (!out || !out->getLength())) ||
       (keptObject && (!keep || !keep->getLength()))) {
        io.row("\nThena WLAN dma32 adt=invalid reason=property ownership=unknown read_only=1\n");
    } else if(pageBytes!=PAGE_SIZE) {
        io.row("\nThena WLAN dma32 adt=invalid reason=page-size page_bytes=%u ownership=unknown read_only=1\n",
               unsigned(PAGE_SIZE));
    } else {
        const Table outside=out ? Table{out->getBytesNoCopy(),out->getLength()} : Table{};
        const Table kept=keep ? Table{keep->getBytesNoCopy(),keep->getLength()} : Table{};
        const Geometry vm{gDramBase,gDramSize,gPhysBase,pageBytes};
        const auto s=audit(outside,kept,vm,[](uint32_t pn){return pmap_valid_page(pn)!=0;});
        report(io,s,outside,vm,ml_outside_memory_pages,ml_outside_memory_refused);
    }
    if(keptObject)keptObject->release();
    if(outsideObject)outsideObject->release();
}

// Use only after enumeration, with no driver lock or MMIO mapping held.
// IOBufferMemoryDescriptor.cpp:315-347 auto-prepares wired descriptors.
// release() completes and frees them (IOMemoryDescriptor.cpp:2565).
// The Latitude CPM patch preserves the address mask for a single page as
// well as the MHI segment. Both requests may run native zone reclamation.
struct KernelPages {
    ppnum_t first=pmap_first_pnum,array=vm_pages_first_pnum;
    bool valid(uint32_t pn) const {return pmap_valid_page(pn)!=0;}
    uint64_t translate(uintptr_t va) const {return kvtophys(va);}
};
template<class Reader> void checkAllocation(Reader &io,unsigned pageBytes) {
    probeAllocations<IOByteCount>(io,pageBytes,unsigned(PAGE_SIZE),kIOMemoryMapperNone,KernelPages{},
        [](unsigned requested,uint64_t mask) {
            const IOOptionBits options=IOOptionBits(kIODirectionInOut) |
                IOOptionBits(kIOMemoryPhysicallyContiguous) | IOOptionBits(kIOMemoryMapperNone);
            return IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task,options,requested,mask);
        });
}
#endif
} // namespace Memory
} // namespace ThenaWifi
