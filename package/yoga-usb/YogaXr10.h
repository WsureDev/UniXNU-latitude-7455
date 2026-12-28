// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "NativeLegacyRequest.h"

// 26C5035r NativeMetal imports 'b3a8' as BGR10A2Unorm + A8. This CPU
// scanout is for that linear, full-screen composite only (no HDR).
static inline bool yogaXr10(uint32_t format, uint32_t planes) {
    return format == 0x62336138u && planes == 2;
}

// Match the pinned NativeMetal fallback for bpr == 0. The aggregate
// IOSurface stride can also name the A8 plane. Reject ambiguous layouts.
// Cap the sizes before doing arithmetic and require both complete planes.
static inline uint64_t yogaScanoutStride(uint32_t format, uint32_t planes,
        uint64_t w, uint64_t h, uint64_t raw, uint64_t allocation) {
    if (!yogaXr10(format, planes)) return raw;
    if (!w || !h || w > 16384 || h > 16384) return 0;
    const uint64_t alpha = (w + 63) & ~63ULL;
    const uint64_t rgb = (4 * w + 63) & ~63ULL;
    if (raw && raw != alpha && raw != rgb) return 0;
    if (allocation < (rgb + alpha) * h) return 0;
    return rgb;
}

// Scalar 32-bit stores to the GOP mapping. Discard the unused top bits
// of BGR10A2. Only the visible rectangle is copied, never the A8 plane.
static inline bool yogaCopyXr10Rows(volatile void *dst, uint64_t dstBytes,
        uint64_t dstStride, const void *src, uint64_t srcBytes,
        uint64_t srcStride, uint32_t width, uint32_t height) {
    if ((reinterpret_cast<uintptr_t>(src) & 3) || (srcStride & 3) ||
        !native_legacy_copy_layout(dst, dstBytes, dstStride,
                                   src, srcBytes, srcStride, width, height)) return false;
    auto *d = static_cast<volatile uint8_t *>(dst);
    const auto *s = static_cast<const uint8_t *>(src);
    for (uint32_t y = 0; y < height; ++y) {
        const auto *in = reinterpret_cast<const uint32_t *>(s + y * srcStride);
        auto *out = reinterpret_cast<volatile uint32_t *>(d + y * dstStride);
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t p = in[x];
            out[x] = 0xff000000u | ((p >> 2) & 0xffu) |
                     ((p >> 4) & 0xff00u) | ((p >> 6) & 0xff0000u);
        }
    }
    return true;
}
