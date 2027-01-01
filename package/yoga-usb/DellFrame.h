// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "NativeLegacyRequest.h"

// The firmware controls scanout. Never read this mapping back or reprogram
// the panel. Only normal memory is cached across two validated, gated swaps.
static inline bool dellPanelSize(uint32_t w,uint32_t h) {
    return w==2560 && (h==1596 || h==1600);
}

// The display work loop owns at most three read-only mappings (72 MiB).
// Every swap still calls IOMemoryDescriptor::map(). IOKit may share the
// existing object after checking task, options and extent. Never reuse a
// saved address or infer compatibility from the request/IOSurface pointer.
enum DellViewEvent : unsigned { DellUncached, DellShared, DellAdded, DellReplaced };
template<class Mapping> struct DellReadViews {
    static constexpr unsigned slots=3;
    Mapping *held[slots]={};
    unsigned epoch=0;
    uint64_t lastUse=0;
    void clear() {
        epoch=0;lastUse=0;
        for(auto &entry:held) {
            Mapping *old=entry;entry=nullptr;
            if(old)old->release();
        }
    }
    void begin(bool eligible,unsigned generation,uint64_t t) {
        // Expire at the next request after an idle period. Power changes
        // only bump the epoch from PM context, never unmap from that thread.
        if(!eligible || epoch!=generation || t<lastUse || t-lastUse>1000000)clear();
        epoch=eligible ? generation : 0;
    }
    // Called only after the copy and store barrier. Transfer the current
    // reference on a miss. A hit has an extra reference from map(), which
    // the caller releases as usual. The cache supplies no pointer to read.
    unsigned finish(Mapping *&current,bool eligible,unsigned generation,uint64_t t) {
        if(!eligible || !current || !epoch || generation!=epoch ||
           !current->getLength() || current->getLength()>(24ull<<20)) {
            clear();return DellUncached;
        }
        lastUse=t;
        unsigned i=0;
        while(i<slots && held[i]!=current)++i;
        const bool hit=i<slots;
        if(!hit)i=slots-1;
        Mapping *old=held[i];
        for(;i>0;--i)held[i]=held[i-1];
        held[0]=current;
        if(hit)return DellShared;
        current=nullptr;
        if(old) {old->release();return DellReplaced;}
        return DellAdded;
    }
};
static inline bool dellViewEligible(bool xr10,bool direct,bool bypass,uint32_t w,uint32_t h,
        uint64_t stride,uint64_t allocation,uint64_t extent) {
    // Only the verified linear color + A8 layout, on this board. Other
    // formats, a short descriptor or excess backing use one-shot maps.
    return xr10 && !direct && !bypass && dellPanelSize(w,h) && stride==uint64_t(w)*4 &&
           allocation>=uint64_t(w)*h*5 && allocation<=extent && extent<=(24ull<<20);
}

// The copy reads only the tightly packed color plane on this panel. Keep
// the original maintenance range for all other formats and layouts.
static inline uint64_t dellCacheExtent(uint32_t w,uint32_t h,uint64_t stride,
        uint64_t alloc,uint64_t mapped,bool xr10) {
    const uint64_t visible=uint64_t(w)*4*h;
    if(xr10 && dellPanelSize(w,h) && stride==uint64_t(w)*4 &&
       visible<=alloc && alloc<=mapped) return visible;
    return mapped;
}
static inline bool dellCanReuse(bool valid,unsigned painted,unsigned power,bool previous,bool mode) {
    return valid && painted==power && previous==mode;
}

// A matching shadow holds *source* words. XR10 bits discarded by the
// conversion do not dirty the corresponding output pixel. The caller
// invalidates on a format switch, loss of ownership or a power transition.
// All loads below are from normal RAM, never from the GOP mapping.
static inline bool dellSameTile(const uint32_t *in,const uint32_t *old,uint64_t mask) {
    uint64_t delta=0;
    for(unsigned i=0;i<16;i+=2) {
        uint64_t a,b;
        // Source and shadow may each be aligned to only four bytes.
        __builtin_memcpy(&a,in+i,sizeof(a));
        __builtin_memcpy(&b,old+i,sizeof(b));
        delta|=a^b;
    }
    return !(delta&mask);
}
static constexpr uint64_t dellBothLanes(uint32_t word) {
    return word | (uint64_t(word)<<32);
}
// The channel masks discard all bits shifted across the 32-bit boundary.
// Both lanes use the same scalar integer operations, including on kernels
// built with -mgeneral-regs-only.
static inline uint64_t dellPixels(uint64_t p,bool xr10) {
    return xr10 ? (dellBothLanes(0xff000000u) | ((p>>2)&dellBothLanes(0xffu)) |
                   ((p>>4)&dellBothLanes(0xff00u)) | ((p>>6)&dellBothLanes(0xff0000u))) : p;
}
static inline void dellWritePair(volatile uint32_t *out,uint32_t *back,uint64_t pixels,bool xr10) {
    // NativeLegacyRequest.h uses aligned 64-bit volatile stores on this GOP.
    // Shadow RAM can be only word-aligned. Never copy from the destination.
    typedef uint64_t __attribute__((__may_alias__)) GopPair;
    __builtin_memcpy(back,&pixels,sizeof(pixels));
    *reinterpret_cast<volatile GopPair *>(out)=dellPixels(pixels,xr10);
}
// Keep the first/forced paint linear. On a sparse swap, convert only the
// dirty pixels. Never read the A8 plane, GOP or row padding.
__attribute__((noinline,unused)) static uint64_t dellCopyChanged(volatile void *dst,uint64_t dstBytes,uint64_t dstStride,
        const void *src,uint64_t srcBytes,uint64_t srcStride,uint32_t width,uint32_t height,
        void *shadow,uint64_t shadowBytes,bool valid,bool xr10) {
    if (!native_legacy_copy_layout(dst,dstBytes,dstStride,src,srcBytes,srcStride,width,height) ||
        !shadow || (reinterpret_cast<uintptr_t>(shadow)&3) ||
        (reinterpret_cast<uintptr_t>(src)&3) || (srcStride&3) ||
        (width&15) || shadowBytes!=uint64_t(width)*height*4 ||
        reinterpret_cast<uintptr_t>(shadow)>UINTPTR_MAX-shadowBytes) return UINT64_MAX;
    auto *back=static_cast<uint32_t *>(shadow);
    const auto *s=static_cast<const uint8_t *>(src);
    auto *d=static_cast<volatile uint8_t *>(dst);
    uint64_t bytes=0;
    for(uint32_t y=0;y<height;++y) {
        const auto *in=reinterpret_cast<const uint32_t *>(s+y*srcStride);
        auto *out=reinterpret_cast<volatile uint32_t *>(d+y*dstStride);
        // A padded stride can alternate alignment. The validated tile width
        // guarantees that a pair never crosses a row or enters its padding.
        const bool aligned=!(reinterpret_cast<uintptr_t>(out)&(sizeof(uint64_t)-1));
        if(!valid) {
            if(aligned) {
                for(uint32_t x=0;x<width;x+=16) {
#if defined(__clang__)
#pragma clang loop unroll(full)
#endif
                    for(unsigned j=0;j<16;j+=2) {
                        uint64_t pixels;
                        __builtin_memcpy(&pixels,in+x+j,sizeof(pixels));
                        dellWritePair(out+x+j,back+x+j,pixels,xr10);
                    }
                }
            } else {
                for(uint32_t x=0;x<width;++x) {
                    const uint32_t p=in[x];
                    back[x]=p;
                    out[x]=uint32_t(dellPixels(p,xr10));
                }
            }
            bytes+=uint64_t(width)*4;
        } else {
            const uint32_t mask=xr10 ? 0x3fcff3fcu : 0xffffffffu;
            const uint64_t pair=dellBothLanes(mask);
            for(uint32_t x=0;x<width;x+=16) {
                if(dellSameTile(in+x,back+x,pair))continue;
                // Keep pair offsets constant across one existing 16-pixel
                // tile. This separates address generation from lane tests.
#if defined(__clang__)
#pragma clang loop unroll(full)
#endif
                for(unsigned j=0;j<16;j+=2) {
                    const unsigned col=x+j;
                    uint64_t pixels,previous;
                    __builtin_memcpy(&pixels,in+col,sizeof(pixels));
                    __builtin_memcpy(&previous,back+col,sizeof(previous));
                    const uint64_t changed=(pixels^previous)&pair;
                    if(aligned && uint32_t(changed) && (changed>>32)) {
                        dellWritePair(out+col,back+col,pixels,xr10);
                        bytes+=sizeof(pixels);
                        continue;
                    }
                    if(!changed)continue;
                    // A sparse change must not rewrite its clean neighbour.
                    for(unsigned k=0;k<2;++k) {
                        const unsigned lane=col+k;
                        const uint32_t p=in[lane];
                        if(!((p^back[lane])&mask))continue;
                        back[lane]=p;
                        out[lane]=uint32_t(dellPixels(p,xr10));
                        bytes+=sizeof(p);
                    }
                }
            }
        }
        back+=width;
    }
    return bytes;
}

extern "C" void dell_frame_source(bool xr10,bool half);
extern "C" void dell_frame_sync(bool complete,unsigned waited);
extern "C" void dell_frame_poll(unsigned reason,uint64_t us,unsigned depth);
extern "C" void dell_frame_work(uint64_t mapUs,uint64_t copyUs);
extern "C" void dell_frame_view(unsigned event,uint64_t openUs,uint64_t flushUs,
                                uint64_t closeUs,uint64_t writes,uint64_t copyUs);
extern "C" void dell_pad_paint(void);
extern "C" unsigned dell_setup_divisor(void);
extern "C" unsigned dell_submit_us(void);
extern "C" void dell_present_slot(unsigned interval,uint64_t waited,bool failed);
extern "C" void dell_refresh_request(void);

// All fields are owned by the display's work loop. The previous admission
// bounds the next delay even if another queue kick arrives before the timer.
// Never retain surfaces, publish a completion, or sleep while holding a gate.
struct DellPresentClock {
    uint64_t admittedUs=0,heldUs=0,readyAt=0;
    unsigned generation=0;
    void newHead() {heldUs=readyAt=0;}
    void reset() {newHead();admittedUs=0;generation=0;}
    template<class Timer>
    bool defer(Timer *timer,uint64_t now,uint64_t mach,unsigned epoch,unsigned period) {
        if(!timer || !period) {reset();return false;}
        // Preserve the sampler's requested interval. A second ceiling here
        // would override slower thermal bands and hide the actual request.
        if(generation!=epoch || now<admittedUs || (heldUs && now<heldUs))reset();
        generation=epoch;
        const uint64_t elapsed=now-admittedUs;
        const bool pending=admittedUs && elapsed<period;
        if(pending && timer->setTimeoutUS(period-unsigned(elapsed))==0) {
            if(!heldUs) {heldUs=now;readyAt=mach;}
            return true;
        }
        // Timer failure must not strand a GPU-complete queue head.
        // Admission still requires the caller's full fence validation.
        dell_present_slot(period,heldUs ? now-heldUs : 0,pending);
        admittedUs=now;
        return false;
    }
};

// The macOS compositor can use refresh attributes without a VSync client.
// Accept only the original 60 Hz interval (floor or nearest in 32.32).
// Keep the original maximum/step for variable ranges that include 30 Hz.
static inline bool dellRefreshRange(uint64_t *words,bool fixed,uint64_t ticks) {
    constexpr uint64_t base=(1ull<<32)/60,limit=(1ull<<32)/30;
    if(!words || !ticks || (words[0]!=base && words[0]!=base+1) || !words[1])return false;
    const bool locked=fixed || (words[0]==words[2] && words[1]==words[3]);
    if(!locked && (words[2]<limit || words[3]<ticks))return false;
    words[0]=limit;words[1]=ticks;
    if(locked) {words[2]=limit;words[3]=ticks;}
    return true;
}
