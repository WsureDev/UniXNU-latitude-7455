// SPDX-License-Identifier: BSD-2-Clause-Patent
// Build with -Ipackage/yoga-usb -I<resolved tree>/drivers/GopFramebuffer.
#include <cassert>
#include <cstdio>
#include <vector>
#include "YogaXr10.h"

static constexpr uint32_t b3a8 = 0x62336138;
static void exercise(uint32_t w, uint32_t visible, uint32_t surface, uint32_t padding) {
    constexpr uint32_t guard = 0x81234567;
    const uint64_t color = (4ULL * w + 63) & ~63ULL;
    const uint64_t alpha = (uint64_t(w) + 63) & ~63ULL;
    const uint64_t total = (color + alpha) * surface;
    const uint64_t dest = 4ULL * w + padding;
    const uint64_t destBytes = dest * visible;
    assert(yogaScanoutStride(b3a8, 2, w, surface, alpha, total) == color);
    assert(yogaScanoutStride(b3a8, 2, w, surface, color, total) == color);
    assert(yogaScanoutStride(b3a8, 2, w, surface, 0, total) == color);
    assert(!yogaScanoutStride(b3a8, 2, w, surface, 1, total));
    assert(!yogaScanoutStride(b3a8, 2, w, surface, alpha, total - 1));
    assert(native_legacy_surface_bounds(w, visible, color, total, total));
    assert(!native_legacy_surface_bounds(w, visible, color, total, total - 1));
    std::vector<uint32_t> src(total / 4, guard);
    std::vector<uint32_t> dst(destBytes / 4 + 2, guard);
    auto *p = dst.data() + 1;
    for (uint32_t y = 0; y < visible; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t b = x & 1023, g = y & 1023, r = (x ^ y) & 1023;
            src[(color / 4) * y + x] = b | (g << 10) | (r << 20) | ((x & 3) << 30);
        }
    }
    assert(!yogaCopyXr10Rows(p, destBytes - 1, dest, src.data(), total, color, w, visible));
    assert(!yogaCopyXr10Rows(p, destBytes, dest, src.data(), color * visible - 1, color, w, visible));
    assert(!yogaCopyXr10Rows(p, destBytes, dest, src.data(), total, color, w, visible + 1));
    assert(!yogaCopyXr10Rows(p, destBytes, dest, src.data(), total, alpha, w, visible));
    assert(!yogaCopyXr10Rows(p, destBytes, dest, src.data(), total, UINT64_MAX - 3, w, visible));
    assert(!yogaCopyXr10Rows(p, destBytes, dest, src.data(), total, color, 0, visible));
    assert(!yogaCopyXr10Rows(p, destBytes, dest, src.data(), total, color, w, 0));
    assert(!yogaCopyXr10Rows(p, destBytes, dest, nullptr, total, color, w, visible));
    assert(!yogaCopyXr10Rows(p, destBytes, dest, (const char *)src.data() + 1, total, color, w, visible));
    assert(!yogaCopyXr10Rows((char *)p + 1, destBytes, dest, src.data(), total, color, w, visible));
    for (uint32_t v : dst) assert(v == guard);
    assert(yogaCopyXr10Rows(p, destBytes, dest, src.data(), total, color, w, visible));
    for (uint32_t y = 0; y < visible; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t rgb = ((x & 1023) / 4) + ((y & 1023) / 4) * 256
                               + (((x ^ y) & 1023) / 4) * 65536;
            assert(p[(dest / 4) * y + x] == 0xff000000u + rgb);
        }
        for (uint32_t x = w; x < dest / 4; ++x) assert(p[(dest / 4) * y + x] == guard);
    }
    assert(dst.front() == guard && dst.back() == guard);
    std::printf("PASS b3a8 %ux%u surface=%u src=%llu dst=%llu\n",
                w, visible, surface, (unsigned long long)color, (unsigned long long)dest);
}
int main() {
    assert(!yogaXr10(b3a8, 0) && !yogaXr10(b3a8, 1) && !yogaXr10(b3a8, 3));
    assert(!yogaXr10(0x42475241, 2) && !yogaXr10(0x52476841, 0));
    assert(yogaScanoutStride(0x42475241, 0, 2560, 1596, 10240, 0) == 10240);
    assert(yogaScanoutStride(0x52476841, 0, 2560, 1596, 20480, 0) == 20480);
    assert(!yogaScanoutStride(b3a8, 2, UINT64_MAX, 1, 0, UINT64_MAX));
    assert(!yogaScanoutStride(b3a8, 2, 1, UINT64_MAX, 0, UINT64_MAX));
    assert(!yogaScanoutStride(b3a8, 2, 0, 1, 0, UINT64_MAX));
    assert(!yogaScanoutStride(b3a8, 2, 1, 0, 0, UINT64_MAX));
    exercise(2560, 1596, 1596, 0);
    exercise(2560, 1596, 1600, 0);
    exercise(2560, 1600, 1600, 0);
    exercise(2944, 1840, 1840, 0);
    exercise(131, 11, 16, 20);
}
