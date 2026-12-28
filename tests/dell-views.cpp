// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exercise the actual patched work-loop block using ordinary allocations.
// map() may return a shared or fresh view. No cached address is ever read.
#include "DellFrame.h"
#include <cassert>
#include <cstdio>
#include <vector>
using std::vector;
#define vm_size_t size_t
#define addr64_t uintptr_t
#define OSSafeReleaseNULL(p) do { if(p){ (p)->release(); (p)=nullptr; } } while(0)
enum {kIOMapAnywhere=1,kIOMapReadOnly=2,kIOMapCopybackCache=4,
      kIOReturnSuccess=0,kIOReturnNoMemory=1,kIOReturnNotReady=2};
static constexpr uint32_t width=2560,height=1596;
static constexpr uint64_t sourceStride=width*4,length=uint64_t(height)*sourceStride;
static constexpr uint64_t allocation=length+length/4;
static unsigned refs,opens,creates,releases,barriers,flushes,paints,errors,commits,lastAction;
static uint64_t clockUs=12345,written;
static bool canCopy=true;
static uint64_t nowUs(){return ++clockUs;}
static uint64_t mach_absolute_time(){return clockUs;}
static void *IOMallocAligned(size_t,unsigned){assert(false);return nullptr;}
struct IOMemoryMap {
    vector<uint32_t> words=vector<uint32_t>(allocation/4);
    unsigned held=0,fail=0;
    bool invalid=false;
    uint64_t bytes=allocation;
    uint64_t getLength() const {return bytes;}
    uintptr_t getVirtualAddress() {return invalid?0:uintptr_t(words.data());}
    IOMemoryMap *map(unsigned flags){
        ++opens;assert(flags==7);
        if(fail){--fail;return nullptr;}
        if(!held)++creates;
        ++refs;++held;return this;
    }
    void release(){
        assert(held && refs);
        --held;--refs;++releases;
    }
};
static void flush_dcache64(uintptr_t address,unsigned size,bool phys) {
    assert(address && !phys && size==length);
    ++flushes;
}
static bool native_legacy_prepare_scanout(){return canCopy;}
static void native_legacy_transfer_observed(int rc,int,uint64_t n){
    if(rc) {assert(!n);++errors;} else assert(n==length);
}
static void native_legacy_copy_timing_observed(uint64_t ticks,uint64_t bytes) {
    assert(ticks==1);written=bytes;
}
extern "C" void dell_pad_paint(){assert(barriers>paints);++paints;}
extern "C" void dell_frame_source(bool xr,bool half){assert(xr && !half);}
extern "C" void dell_frame_work(uint64_t mapUs,uint64_t copyUs){assert(mapUs==2 && copyUs==1);}
extern "C" void dell_frame_view(unsigned event,uint64_t o,uint64_t f,uint64_t c,uint64_t n,uint64_t t){
    assert(o==1 && f==1 && c==1 && n==written && t==1);lastAction=event;
}
struct Device {
    DellReadViews<IOMemoryMap> dellViews;
    unsigned dellPowerEpoch=1,dellPaintEpoch=0;
    bool xr10=true,half=false,directOn=false,gpuBypass=false,transferred=false;
    bool dellWasXr10=false,shadowValid=false;
    vector<uint32_t> back=vector<uint32_t>(length/4);
    void *shadow=back.data();
    uint64_t shadowBytes=length;
    IOMemoryMap screen,*bootMapping=&screen;
    struct {uint64_t v_rowBytes=sourceStride;} video;
    int request=0;
    void countFormat(int v){assert(v==9);}
    void obsPath(int v){assert(v==5);}
    void finishTransfer(int,bool,uint64_t){assert(transferred);transferred=false;++commits;}
    void step(IOMemoryMap *memory){
#include "views.inc"
        OSSafeReleaseNULL(source);assert(false);
    }
};
int main(){
    Device d;
    IOMemoryMap m[4];
    for(unsigned i=0;i<4;++i)m[i].words[42]=4*(i+1);
    for(unsigned i=0;i<21;++i) {
        auto &next=m[i%3];
        d.step(&next);
        assert(lastAction==(i<3 ? DellAdded:DellShared));
        assert(written==(i?4:length) && d.screen.words[42]==0xff000001u+(i%3));
        assert(refs==(i<3?i+1:3u) && next.held==1);
    }
    assert(creates==3 && opens==21 && flushes==21 && barriers==21 && commits==21 && paints==21);
    d.step(&m[2]);assert(!written && paints==21 && lastAction==DellShared);
    // Change a retained source in place. All pixels must still be checked.
    m[2].words[42]=0x3fffffffu;d.step(&m[2]);
    assert(written==4 && d.screen.words[42]==0xffffffffu && lastAction==DellShared);
    d.step(&m[0]);d.step(&m[3]);
    assert(lastAction==DellReplaced && !m[1].held && refs==3);
    std::puts("PASS real map/copy on RAM, three alternating surfaces, 21 map calls and flushes, 3 simulated constructions, LRU and in-place edits");

    ++d.dellPowerEpoch;d.step(&m[0]);
    assert(lastAction==DellAdded && written==length && refs==1 && !m[3].held);
    clockUs+=1000001;d.step(&m[0]);assert(lastAction==DellAdded && refs==1);
    d.gpuBypass=true;d.step(&m[2]);assert(lastAction==DellUncached && !refs);
    d.gpuBypass=false;d.step(&m[2]);assert(lastAction==DellAdded && refs==1);
    m[1].fail=1;const unsigned before=opens;
    d.step(&m[1]);assert(lastAction==DellUncached && opens==before+2 && !refs);
    d.step(&m[2]);m[0].fail=2;
    const unsigned previous=commits;
    d.step(&m[0]);assert(!refs && errors==1 && commits==previous);
    m[1].invalid=true;d.step(&m[1]);m[1].invalid=false;
    m[1].bytes=allocation-1;d.step(&m[1]);m[1].bytes=allocation;
    canCopy=false;d.step(&m[0]);canCopy=true;
    assert(!refs && errors==4 && commits==previous);
    d.step(&m[1]);assert(refs==1);
    d.dellViews.clear();d.dellViews.clear();
    assert(!refs && releases+3==opens);
    assert(!dellViewEligible(false,false,false,width,height,sourceStride,allocation,allocation));
    assert(!dellViewEligible(true,true,false,width,height,sourceStride,allocation,allocation));
    assert(!dellViewEligible(true,false,false,width,height,sourceStride+4,allocation,allocation));
    assert(!dellViewEligible(true,false,false,width,height,sourceStride,allocation-1,allocation));
    assert(!dellViewEligible(true,false,false,width,height,sourceStride,allocation,(24ull<<20)+1));
    std::puts("PASS view ownership, epoch, idle, pressure retry, map and context failures, size limits and balanced release");
}
