// SPDX-License-Identifier: MIT
// Synthetic DarwinBoot records and XNU pmap bits. No physical mappings.
#include "DellWifiMemory.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using namespace ThenaWifi::Memory;

struct Property {
    std::vector<uint8_t> bytes{0}; // deliberately unaligned first record
    void add(uint64_t base,uint64_t size) {
        for(auto v:{base,size})for(unsigned i=0;i<sizeof(v);++i) {
            bytes.push_back(uint8_t(v));
            v>>=8;
        }
    }
    Table table() const {return {bytes.data()+1,unsigned(bytes.size()-1)};}
};
struct Log {
    std::string text;
    template<class... Args> void row(const char *format,Args... args) {
        char buf[512]; // dell_bootlog_row wire size, same as BoardReader::row
        const int n=std::snprintf(buf,sizeof(buf),format,args...);
        assert(n>0 && unsigned(n)<sizeof(buf) && buf[n-1]=='\n');
        assert(std::string(buf).find("\nThena WLAN ")==0);
        text.append(buf,n);
    }
    void has(const char *s) const {assert(text.find(s)!=std::string::npos);}
};
// Synthetic 4 KiB pages straddling the DMA32 boundary.
constexpr unsigned page=4096;
constexpr uint64_t lo=dma32End-16*page;
constexpr Geometry vm={lo,2*dma32End,2*dma32End,page};
static bool unexpected(uint32_t) {assert(false);return false;}

static void splitRuns() {
    Property out,keep;
    out.add(lo,4*page);
    out.add(lo+4*page,6*page); // adjacent
    out.add(lo+12*page,8*page); // gap and upper half above DMA32
    out.add(dma32End+8*page,page);
    out.add(0,0);
    keep.add(lo+13*page,page);
    keep.add(lo+4*page,2*page);
    keep.add(lo+3*page,2*page); // unsorted overlap counts once
    keep.add(lo+10*page,page); // outside the supplied runs
    const auto before=out.bytes;
    std::vector<unsigned> seen;
    const auto s=audit(out.table(),keep.table(),vm,[&](uint32_t pn){
        const unsigned index=pn-unsigned(lo/page);
        seen.push_back(index);
        return index<=1 || (index>=6 && index<=9) || index==12;
    });
    assert(!s.error && s.outsideEntries==4 && s.keptEntries==4);
    assert(out.bytes==before);
    assert((seen==std::vector<unsigned>{0,1,2,3,4,5,6,7,8,9,12,13,14,15}));
    assert(s.listed.pages==14 && s.listed.longest==10 && s.listed.base==lo);
    assert(s.kept==4 && !s.skipped && !s.keptManaged);
    assert(s.unkept.pages==10 && s.unkept.longest==4 && s.unkept.base==lo+6*page);
    assert(s.adopted.pages==7 && s.adopted.longest==4 && s.adopted.base==lo+6*page);
    assert(s.unmanaged.pages==3 && s.unmanaged.longest==2 && s.unmanaged.base==lo+14*page);
    Log log;
    report(log,s,out.table(),vm,20,12);
    log.has("adt=ok outside_entries=4 outside_slots=5 kept_entries=4 page_bytes=4096");
    log.has("listed_pages=14 kept_pages=4 skipped_pages=0 adopted_pages=7 unmanaged_pages=3");
    log.has("adopted_max=4 adopted_base=ffff6000 unmanaged_max=2 unmanaged_base=ffffe000");
    log.has("all_adopted=20 all_refused=12 ownership=unknown read_only=1");
    // A contradictory pmap bit must never add a kept page to either run.
    const auto conflict=audit(out.table(),keep.table(),vm,[](uint32_t){return true;});
    assert(conflict.keptManaged==4 && conflict.adopted.pages==10 && !conflict.unmanaged.pages);
}

static void geometry() {
    Property out;
    out.add(lo-page,2*page); // starts below DRAM
    out.add(lo+page,page);
    out.add(dma32End-page,2*page); // ends above the managed-window base
    Geometry bounds=vm;
    bounds.physBase=dma32End;
    auto s=audit(out.table(),{},bounds,[](uint32_t pn){
        assert(pn==lo/page+1);
        return false;
    });
    assert(!s.error && s.listed.pages==4 && s.skipped==3 && !s.keptEntries);
    assert(!s.adopted.pages && s.unmanaged.pages==1 && s.unmanaged.base==lo+page);
    bounds.physBase=vm.physBase;
    bounds.dramBytes=page;
    s=audit(out.table(),{},bounds,unexpected);
    assert(!s.error && s.skipped==s.listed.pages && !s.unkept.pages);

    Property empty;
    empty.add(0,0);
    s=audit(empty.table(),{},vm,unexpected);
    assert(!s.error && !s.listed.pages && !s.outsideEntries);
    // Use all supplied records. The page geometry need not be the board's.
    Geometry large=vm;
    large.pageBytes=4*page;
    Property full;
    for(auto pa=lo;pa<dma32End;pa+=large.pageBytes)full.add(pa,large.pageBytes);
    s=audit(full.table(),{},large,[](uint32_t pn){
        assert(pn>=lo/(4*page) && pn<dma32End/(4*page));
        return true;
    });
    assert(!s.error && s.outsideEntries==full.table().slots() && s.adopted.longest==4);
}

static void reject(Table outside,Table kept,const char *error,Geometry bounds=vm) {
    const auto s=audit(outside,kept,bounds,unexpected);
    assert(s.error && !std::strcmp(s.error,error) && !s.listed.pages);
    Log log;
    report(log,s,outside,bounds,0,0);
    log.has(error);
    log.has("ownership=unknown read_only=1");
    assert(log.text.find("listed_pages=")==std::string::npos);
}
static void malformed() {
    Property valid;
    valid.add(lo,page);
    reject({},{},"outside-missing");
    auto partial=valid.table();
    --partial.bytes;
    reject(partial,{},"outside-format");
    reject(valid.table(),partial,"kept-format");
    reject(valid.table(),{nullptr,Table::pairBytes},"kept-format");
    reject(valid.table(),{},"geometry",{lo,page,vm.physBase,0});
    reject(valid.table(),{},"geometry",{lo,~uint64_t(0),vm.physBase,page});
    for(Range bad:{Range{lo+page,0},Range{lo+page,page-1},Range{lo+page+1,page},
                   Range{~uint64_t(0)-page+1,page}}) {
        auto broken=valid;
        broken.add(bad.base,bad.size);
        reject(broken.table(),{},"outside-format");
        reject(valid.table(),broken.table(),"kept-format");
    }
    auto hole=valid;
    hole.add(0,0);
    hole.add(lo+page,page);
    reject(hole.table(),{},"outside-format");
    auto duplicate=valid;
    duplicate.add(lo,page);
    reject(duplicate.table(),{},"outside-format");
    Property overlap;
    overlap.add(lo,2*page);
    overlap.add(lo+page,page);
    reject(overlap.table(),{},"outside-format");
}

struct Descriptor {
    uint64_t pa,length;
    bool held=false;
    unsigned reads=0,releases=0;
    static constexpr unsigned mapperNone=1; // token in the mock API
    uint64_t getPhysicalSegment(unsigned offset,uint64_t *size,unsigned options) {
        assert(held && !offset && options==mapperNone && !reads);
        ++reads;
        *size=length;
        return pa;
    }
    void *getBytesNoCopy() const {
        assert(held && !releases && reads==1);
        return reinterpret_cast<void *>(uintptr_t(pa+dma32End));
    }
    void release() {
        assert(held && reads==1 && !releases);
        held=false;
        ++releases;
    }
};
struct View {
    uint32_t first=1,array=uint32_t(dma32End/page);
    const Descriptor *small,*large;
    bool valid(uint32_t pn) {
        assert(small->held!=large->held);
        return pn>=first && pn<array;
    }
    uint64_t translate(uintptr_t va) {
        assert(small->held!=large->held && va>=dma32End);
        return va-dma32End;
    }
};
static void allocations(Descriptor small,Descriptor large,unsigned vmPageBytes=page) {
    Log log;
    unsigned calls=0;
    const View view{1,uint32_t(dma32End/page),&small,&large};
    probeAllocations<uint64_t>(log,page,vmPageBytes,Descriptor::mapperNone,view,
        [&](unsigned bytes,uint64_t mask)->Descriptor * {
            assert(!small.held && !large.held && mask==dma32End-page);
            assert(calls<2 && bytes==(calls ? mhiSblBytes:page));
            auto &d=calls++ ? large:small;
            if(!d.pa && !d.length)return nullptr;
            d.held=true;
            return &d;
        });
    const bool mismatch=vmPageBytes!=page;
    assert(calls==(mismatch ? 0u:2u));
    Log header;
    header.row("\nThena WLAN lowmem pmap_first=%x array_first=%x max=%x\n",
               view.first,view.array,unsigned((dma32End-1)/vmPageBytes));
    assert(log.text.find(header.text)==0);
    log.text.erase(0,header.text.size());
    auto check=[&](const char *purpose,unsigned requested,const Descriptor &d) {
        const bool obtained=!mismatch && (d.pa || d.length);
        assert(!d.held && d.reads==unsigned(obtained) && d.releases==unsigned(obtained));
        const char *status=mismatch ? "page-size" :
            !obtained ? "failed" : (!d.pa || !d.length) ? "no-segment" :
            d.length!=requested ? "length" : d.pa%page ? "alignment" :
            d.pa>dma32End-requested ? "range" : "ok";
        const auto line=std::string("\nThena WLAN alloc32 purpose=")+purpose+
            " requested_bytes="+std::to_string(requested)+" result="+status+
            " segment_bytes="+std::to_string(obtained ? d.length:0)+
            " released="+std::to_string(unsigned(obtained))+" dma=0\n";
        assert(log.text.find(line)==0);
        log.text.erase(0,line.size());
        const unsigned n=!std::strcmp(status,"ok") ? requested/page:0;
        Log row;
        row.row("\nThena WLAN lowmem purpose=%s pages=%u managed=%u radix=%u mapped=%u\n",
                purpose,n,n,n,n);
        assert(log.text.find(row.text)==0);
        log.text.erase(0,row.text.size());
    };
    check("page",page,small);
    check("mhi-sbl",mhiSblBytes,large);
    assert(log.text.empty());
}
static void allocationResults() {
    // Last complete range below 4 GiB, ordinary high page, boundary
    // straddle and 64-bit overflow. Even invalid segments get released.
    allocations({dma32End-page,page},{dma32End-mhiSblBytes,mhiSblBytes});
    allocations({dma32End+page,page},{dma32End-mhiSblBytes+page,mhiSblBytes});
    allocations({dma32End,page},{~uint64_t(0)-page+1,mhiSblBytes});
    allocations({page+1,page},{lo,page});
    allocations({page,page+1},{0,mhiSblBytes});
    allocations({lo,0},{});
    allocations({},{page,mhiSblBytes});
    allocations({lo,page},{page,mhiSblBytes},4*page);
}
static void checkPageCounts() {
    struct Faults {
        uint32_t first=2,array=4;
        bool valid(uint32_t pn) {return pn!=3;}
        uint64_t translate(uintptr_t va) {return va==3*page ? page:va;}
    } view;
    PageChecks partial,unmapped;
    partial.verify(view,page,page,4*page,page);
    assert(partial.pages==4 && partial.managed==3 && partial.radix==1 && partial.mapped==3);
    unmapped.verify(view,0,page,page,page);
    assert(unmapped.pages==1 && unmapped.managed==1 && !unmapped.radix && !unmapped.mapped);
}
int main() {
    checkPageCounts();
    splitRuns();
    geometry();
    malformed();
    allocationResults();
    std::puts("Dell DMA32 ADT, XNU ownership and allocation audit PASS");
}
