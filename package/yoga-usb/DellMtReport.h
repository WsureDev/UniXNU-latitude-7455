// SPDX-License-Identifier: MIT
#pragma once
// Wire format and feature replies adapted from sqlsec/Snapdragon-Hackintosh
// e1ce8a02346cedc916cbd1c2065c2161aee63696, tools/stage1-kc/native-input/hid-mt2.{h,c}.
// The 26C5035r 'Trackpad HID Bridge - MT' personality matches IOHIDInterface
// 05ac:0002, usage 01/02. These fields describe the *virtual* service only.
// No writes or feature queries reach the physical ELAN controller.
/*
MIT License

Copyright (c) 2026 The Snapintosh contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
#include "DellInput.h"

namespace Thena { namespace MT {
constexpr unsigned VENDOR = 0x05acu;
constexpr unsigned PRODUCT = 0x0002u;   /* 2: matches macOS 27 AppleTopCaseHIDEventDriver "Trackpad HID Bridge - MT" */
constexpr unsigned VERSION = 0x0100u;
constexpr unsigned FAMILY = 0x81u;     /* a family MultitouchSupport's path algorithms know */
constexpr unsigned ROWS = 22u;
constexpr unsigned COLUMNS = 30u;
constexpr unsigned BCD = 0x0100u;
constexpr unsigned MAX_PACKET = 0x400u;    /* AMD's own default */

constexpr unsigned REPORT_ID = 0x02u;     /* the outer input report */
constexpr unsigned FRAME_ID = 0x31u;     /* the inner contact frame */
constexpr unsigned VENDOR_REPORT = 0x3fu;     /* declared only, so MaxInputReportSize covers a frame */
constexpr unsigned HEADER_BYTES = 8u;
constexpr unsigned FRAME_HEADER = 4u;
constexpr unsigned CONTACT_BYTES = 9u;

/* The 0x31 frame header's flags (byte 1). Host click off: the physical button is the device button
 * bit, which HSTouch's TrackpadAlgStage takes as the raw button state (and does its own secondary
 * click); host click on would make it detect clicks from contact force instead. */
constexpr unsigned FLAG_BUTTON = 0x01u;
constexpr unsigned FLAG_HOST_CLICK = 0x04u;
constexpr unsigned HOST_CLICK = 0u;

/* Path stages (MTTouch stage numbering): HSTouch counts 1..4 as touching. */
constexpr uint8_t STAGE_MAKE = 3u;
constexpr uint8_t STAGE_TOUCH = 4u;
constexpr uint8_t STAGE_BREAK = 5u;
constexpr uint8_t STAGE_OUT = 7u;

/* Finger types; the parser turns 7 into 12, invalid (a palm). */
constexpr uint8_t FINGER_THUMB = 1u;
constexpr uint8_t FINGER_INDEX = 2u;
constexpr uint8_t FINGER_PALM = 7u;

/* Size codes for a touching contact (the PTP report has no contact size): a finger of about 6 mm
 * major radius in MultitouchSupport's code mapping. Lifting contacts send zeros. */
constexpr unsigned CODE_MAJOR = 20u;
constexpr unsigned CODE_MINOR = 20u;
constexpr unsigned CODE_SIZE = 10u;
constexpr unsigned CODE_PRESSURE = 5u;
constexpr unsigned CODE_ANGLE = 4u;        /* pi/2 */



constexpr int Y_CENTRE = 5000;      /* the parsers add it to 2y */
// Physical dimensions are in 0.01 mm. Each signed position occupies
// 13 bits at 0.02 mm, with (0,0) at the centre before the parser's Y offset.
constexpr int wq=Translator::physicalX/4, hq=Translator::physicalY/4;
static_assert(4*wq==Translator::physicalX && 4*hq==Translator::physicalY,"exact geometry");
static_assert(wq<(1<<12) && hq<(1<<12),"signed 13-bit contact geometry");

/* Report 2 (8 bytes) in a mouse collection, so the interface has usage pair 1/2 and the driver's
 * 8-byte header is a declared report; report 0x3f (ID + 255 bytes) in a Touch Pad collection, so
 * MaxInputReportSize covers the longest frame (MAX_REPORT). Our own bytes. */
static const uint8_t kDescriptor[] = {
    0x05, 0x01,                   /* Usage Page (Generic Desktop) */
    0x09, 0x02,                   /* Usage (Mouse) */
    0xa1, 0x01,                   /* Collection (Application) */
    0x09, 0x01,                   /*   Usage (Pointer) */
    0xa1, 0x00,                   /*   Collection (Physical) */
    0x85, REPORT_ID,      /*     Report ID (2) */
    0x05, 0x09,                   /*     Usage Page (Button) */
    0x19, 0x01, 0x29, 0x03,       /*     Usage Minimum (1), Maximum (3) */
    0x15, 0x00, 0x25, 0x01,       /*     Logical Minimum (0), Maximum (1) */
    0x95, 0x03, 0x75, 0x01,       /*     Report Count (3), Size (1) */
    0x81, 0x02,                   /*     Input (Data, Variable, Absolute) */
    0x95, 0x01, 0x75, 0x05,       /*     Report Count (1), Size (5) */
    0x81, 0x01,                   /*     Input (Constant) */
    0x05, 0x01,                   /*     Usage Page (Generic Desktop) */
    0x09, 0x30, 0x09, 0x31,       /*     Usage (X), Usage (Y) */
    0x15, 0x81, 0x25, 0x7f,       /*     Logical Minimum (-127), Maximum (127) */
    0x75, 0x08, 0x95, 0x02,       /*     Report Size (8), Count (2) */
    0x81, 0x06,                   /*     Input (Data, Variable, Relative) */
    0x95, 0x04, 0x75, 0x08,       /*     Report Count (4), Size (8) */
    0x81, 0x01,                   /*     Input (Constant) */
    0xc0,                         /*   End Collection */
    0xc0,                         /* End Collection */
    0x05, 0x0d,                   /* Usage Page (Digitizer) */
    0x09, 0x05,                   /* Usage (Touch Pad) */
    0xa1, 0x01,                   /* Collection (Application) */
    0x85, VENDOR_REPORT,  /*   Report ID (0x3f) */
    0x06, 0x00, 0xff,             /*   Usage Page (Vendor 0xff00) */
    0x09, 0x0c,                   /*   Usage (0x0c) */
    0x15, 0x00, 0x26, 0xff, 0x00, /*   Logical Minimum (0), Maximum (255) */
    0x75, 0x08, 0x96, 0xff, 0x00, /*   Report Size (8), Count (255) */
    0x81, 0x02,                   /*   Input (Data, Variable, Absolute) */
    0xc0,                         /* End Collection */
};

/* The sensor description AMD and MultitouchSupport cache for a family 0x81 sensor: the region
 * descriptor (two regions) equals the one this 26A428 host's own trackpad publishes; the region
 * parameters are those a family 0x81 sensor reports. They describe image frames, which this
 * device never sends; the path frames use the surface descriptor (D9) only. */
static const uint8_t kRegions[15] = {0x02, 0x01, 0x00, 0x14, 0x01, 0x00, 0x1e, 0x00,
                                     0x02, 0x14, 0x02, 0x01, 0x0e, 0x02, 0x00};
static const uint8_t kRegionParam[6] = {0x00, 0x00, 0x05, 0x00, 0xfc, 0x01};

/* Order of the 0xDB entries: the six reports AMD fetches. */
static const uint8_t kInitReports[6] = {0xd1, 0xd3, 0xd0, 0xa1, 0xd9, 0x7f};

// The DB feature is the longest. Count the ID, version, 6 (LE16 length,
// ID, payload) entries: family, D3, regions, parameters, geometry and status.
constexpr unsigned MAX_FEATURE=2+sizeof(kInitReports)*3+1+12+sizeof(kRegions)+sizeof(kRegionParam)+16+4;
static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v);
    put16(p + 2, v >> 16);
}

/* A report's payload (after its ID byte): the layouts AMD's decodeDeviceProperty reads. */
static uint32_t payload(uint8_t id, uint8_t *p)
{
    switch (id) {
    case 0xd1:                                   /* Family ID */
        p[0] = FAMILY;
        return 1;
    case 0xd3:                                   /* endianness, rows, columns, bcd (big endian), max packet */
        __builtin_memset(p, 0, 12);
        p[0] = 1;                                /* little endian: no swaps in the parsers */
        p[1] = ROWS;
        p[2] = COLUMNS;
        p[3] = (uint8_t)(BCD >> 8);
        p[4] = (uint8_t)BCD;
        put32(p + 8, MAX_PACKET);
        return 12;
    case 0xd0:                                   /* Sensor Region Descriptor */
        __builtin_memcpy(p, kRegions, sizeof(kRegions));
        return (uint32_t)sizeof(kRegions);
    case 0xa1:                                   /* Sensor Region Param */
        __builtin_memcpy(p, kRegionParam, sizeof(kRegionParam));
        return (uint32_t)sizeof(kRegionParam);
    case 0xd9:                                   /* width, height (0.01 mm), xmin, ymin, xmax, ymax */
        put32(p, (uint32_t)(4 * wq));
        put32(p + 4, (uint32_t)(4 * hq));
        put16(p + 8, (uint32_t)(uint16_t)(int16_t)(-2 * wq));
        put16(p + 10, (uint32_t)(uint16_t)(int16_t)(Y_CENTRE - 2 * hq));
        put16(p + 12, (uint32_t)(uint16_t)(int16_t)(2 * wq));
        put16(p + 14, (uint32_t)(uint16_t)(int16_t)(Y_CENTRE + 2 * hq));
        return 16;
    case 0x7f:                                   /* Multitouch Status: no critical error */
        __builtin_memset(p, 0, 4);
        return 4;
    default:
        return 0;
    }
}

inline uint32_t feature(uint8_t id, uint8_t query, uint8_t *buf, uint32_t cap)
{
    uint8_t p[MAX_FEATURE];
    uint32_t n, at;
    if (!buf)
        return 0;
    if (id == 0x01) {                            /* indirect query: [1, id, 0, payload length] */
        if (query == 0xdb) {
            n = feature(0xdb, 0, p, sizeof(p));
            n = n ? n - 1u : 0u;
        } else {
            n = query == 0x01 ? 0u : payload(query, p);
        }
        if (cap < 5u || !n)
            return 0;
        buf[0] = 0x01;
        buf[1] = query;
        buf[2] = 0;
        put16(buf + 3, n);
        return 5;
    }
    if (id == 0xdb) {                            /* version 1, then [u16 length][ID][payload] */
        if (cap < MAX_FEATURE)
            return 0;
        buf[0] = 0xdb;
        buf[1] = 0x01;
        at = 2;
        for (uint32_t i = 0; i < sizeof(kInitReports); i++) {
            n = payload(kInitReports[i], p);
            if (!n || at+3u+n>cap) return 0;
            put16(buf + at, n + 1u);
            buf[at + 2] = kInitReports[i];
            __builtin_memcpy(buf + at + 3, p, n);
            at += 3u + n;
        }
        return at;
    }
    n = payload(id, p);
    if (!n || cap < n + 1u)
        return 0;
    buf[0] = id;
    __builtin_memcpy(buf + 1, p, n);
    return n + 1u;
}

struct Track {
    uint8_t stage, mt_id, finger, elan;
    int16_t x13,y13;
};

static void header(bool button, uint8_t *out, uint32_t ts, int active)
{
    __builtin_memset(out, 0, HEADER_BYTES);
    out[0] = REPORT_ID;
    /* M2: no motion and no buttons in the mouse header; bit 1 of byte 7 tells the driver to ignore
     * it (tracking), bit 0 says touching. */
    out[7] = (uint8_t)(active ? 0x03u : 0x02u);
    out[8] = FRAME_ID;
    out[9] = (uint8_t)(((ts & 0x1fu) << 3) | (HOST_CLICK ? FLAG_HOST_CLICK : 0u) |
                       (button ? FLAG_BUTTON : 0u));
    out[10] = (uint8_t)(ts >> 5);
    out[11] = (uint8_t)(ts >> 13);
}

static void contact(uint8_t *p, const Track *t, uint32_t stage)
{
    uint32_t x = (uint32_t)(uint16_t)t->x13 & 0x1fffu, y = (uint32_t)(uint16_t)t->y13 & 0x1fffu;
    int down = stage <= STAGE_TOUCH;
    p[0] = (uint8_t)x;
    p[1] = (uint8_t)(((x >> 8) & 0x1fu) | ((y & 7u) << 5));
    p[2] = (uint8_t)(y >> 3);
    p[3] = (uint8_t)(((y >> 11) & 3u) | ((t->finger & 7u) << 2) | ((stage & 7u) << 5));
    p[4] = (uint8_t)(down ? CODE_MAJOR : 0u);
    p[5] = (uint8_t)(down ? CODE_MINOR : 0u);
    p[6] = (uint8_t)(down ? CODE_SIZE : 0u);
    p[7] = (uint8_t)(down ? CODE_PRESSURE : 0u);
    p[8] = (uint8_t)((t->mt_id & 0xfu) | (CODE_ANGLE << 5));
}

} } // namespace Thena::MT
