// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "NativeLegacyRequest.h"

// The firmware controls scanout. Never read this mapping back or reprogram
// the panel. Only normal memory is cached across two validated, gated swaps.
static inline bool dellPanelSize(uint32_t w,uint32_t h) {
    return w==2560 && (h==1596 || h==1600);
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
static inline uint32_t dellPixel(uint32_t p,bool xr10) {
    return xr10 ? (0xff000000u | ((p>>2)&0xffu) | ((p>>4)&0xff00u) | ((p>>6)&0xff0000u)) : p;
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
        if(!valid) {
            for(uint32_t x=0;x<width;++x) {
                const uint32_t p=in[x];
                back[x]=p;
                out[x]=dellPixel(p,xr10);
            }
            bytes+=uint64_t(width)*4;
        } else {
            const uint32_t mask=xr10 ? 0x3fcff3fcu : 0xffffffffu;
            const uint64_t pair=mask | (uint64_t(mask)<<32);
            for(uint32_t x=0;x<width;x+=16) {
                if(dellSameTile(in+x,back+x,pair))continue;
                for(unsigned col=x;col<x+16;++col) {
                    const uint32_t p=in[col];
                    if(!((p^back[col])&mask))continue;
                    back[col]=p;
                    out[col]=dellPixel(p,xr10);
                    bytes+=4;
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
