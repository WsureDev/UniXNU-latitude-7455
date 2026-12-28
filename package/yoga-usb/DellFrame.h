// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "NativeLegacyRequest.h"

// The firmware controls scanout. Never read this mapping back or reprogram
// the panel. Only normal memory is cached across two validated, gated swaps.
static inline bool dellPanelSize(uint32_t w,uint32_t h) {
    return w==2560 && (h==1596 || h==1600);
}

// The shadow contains exactly the last BGRA output, even after an XR10 to
// BGRA transition. Compare 16 pixels at a time, committing changed pixels
// with aligned scalar stores. Never read the A8 plane, GOP or row padding.
static inline uint64_t dellCopyChanged(volatile void *dst,uint64_t dstBytes,uint64_t dstStride,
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
        for(uint32_t x=0;x<width;x+=16) {
            uint32_t tile[16];
            __builtin_memcpy(tile,in+x,sizeof(tile));
            if(xr10) {
                for(unsigned i=0;i<16;++i) {
                    const uint32_t p=tile[i];
                    tile[i]=0xff000000u | ((p>>2)&0xffu) | ((p>>4)&0xff00u) | ((p>>6)&0xff0000u);
                }
            }
            if(valid && __builtin_memcmp(tile,back+x,sizeof(tile))==0) continue;
            for(unsigned i=0;i<16;++i) {
                const unsigned col=x+i;
                if(valid && tile[i]==back[col]) continue;
                out[col]=tile[i];
                back[col]=tile[i];
                bytes+=4;
            }
        }
        back+=width;
    }
    return bytes;
}

extern "C" void dell_frame_source(bool xr10,bool half);
extern "C" void dell_frame_sync(bool complete);
