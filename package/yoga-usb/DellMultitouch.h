// SPDX-License-Identifier: MIT
#pragma once
#include "DellMtReport.h"

namespace Thena { namespace MT {
// Windows HidP on this ELAN 04f3:32fb, input 0x54. Offsets include
// report ID and exclude the HID-over-I2C length. Each collection has
// confidence (0x47), tip (0x42), contact ID (0x51), X and Y.
constexpr unsigned ptpHeader=4, ptpStride=5, slots=5, lengthBytes=2;
static_assert(ptpHeader+slots*ptpStride+lengthBytes==inputBytes(Pad),"ELAN parallel contacts");
constexpr unsigned tip=2, confidence=1;
struct Contacts {
    struct Point { unsigned id,x,y; bool palm; };
    Point point[slots];
    unsigned count;
    bool button;
    bool parse(const uint8_t *packet,unsigned len) {
        count=0;
        button=false;
        if (!packet || len!=inputBytes(Pad) || get16(packet)!=len) return false;
        const uint8_t *b=packet+lengthBytes;
        if (b[0]!=0x54 || (b[1]>>4)>slots) return false;
        button=(b[1]&1)!=0;
        unsigned ids=0;
        // Lift slots can still contribute to Contact Count. Check all
        // five collections, including live tips after a vacant slot.
        for (unsigned i=0;i<slots;++i) {
            const auto *c=b+ptpHeader+i*ptpStride;
            if (!(c[0]&tip)) continue;
            const unsigned id=c[0]>>4, x=get16(c+1), y=get16(c+3);
            if ((ids&(1u<<id)) || x>Translator::maxX || y>Translator::maxY) return false;
            ids|=1u<<id;
            point[count++]={id,x,y,!(c[0]&confidence)};
        }
        return count<=unsigned(b[1]>>4);
    }
    bool active() const { return button || count; }
};

// A path emits Make, Touch*, Break, Out. Even if all five slots acquire
// different IDs on every report, no more than three generations overlap.
// 0 is reserved, leaving exactly 15 usable IDs in the 4-bit wire field.
constexpr unsigned tracks=slots*3;
constexpr unsigned prefix=HEADER_BYTES+FRAME_HEADER;
constexpr unsigned capacity=prefix+tracks*CONTACT_BYTES;
static_assert(tracks==(1u<<4)-1 && capacity<=256,"MT2 descriptor and ID capacity");
struct Encoder {
    Track path[tracks];
    unsigned cursor;
    bool button, idlePending;
    bool busy() const {
        if (button || idlePending) return true;
        for (const auto &t:path) if (t.stage) return true;
        return false;
    }
    bool needsTail() const {
        if (idlePending) return true;
        for (const auto &t:path) if (t.stage==STAGE_OUT || t.stage==STAGE_BREAK) return true;
        return false;
    }
    // IDs are stable across reordered PTP slots. A lift and a new tip
    // with the same ELAN ID in successive scans have separate lifetimes.
    Track *allocate() {
        for (unsigned n=0;n<tracks;++n) {
            const unsigned i=cursor;
            cursor=(cursor+1)%tracks;
            if (!path[i].stage) {
                path[i]={STAGE_MAKE,uint8_t(i+1),0,0,0,0};
                return &path[i];
            }
        }
        return nullptr;
    }
    uint8_t finger() const {
        // MTCompactV7 finger types, index to little finger followed by thumb.
        constexpr uint8_t order[slots]={FINGER_INDEX,3,4,5,FINGER_THUMB};
        unsigned used=0;
        for (const auto &t:path)
            if (t.stage==STAGE_TOUCH || t.stage==STAGE_MAKE) used|=1u<<t.finger;
        for (auto f:order) if (!(used&(1u<<f))) return f;
        return FINGER_INDEX;
    }
    static int16_t axis(unsigned v,int half,int span) {
        return int16_t((int(v)*(2*half)+span/2)/span-half);
    }
    bool update(const Contacts &f) {
        button=f.button;
        // First retire absent contacts so their finger types can be reused.
        for (auto &t:path) if (t.stage==STAGE_TOUCH) {
            bool seen=false;
            for (unsigned i=0;i<f.count;++i) seen|=f.point[i].id==t.elan;
            if (!seen) t.stage=STAGE_BREAK;
        }
        for (unsigned i=0;i<f.count;++i) {
            const auto &c=f.point[i];
            Track *found=nullptr;
            for (auto &t:path) if (t.stage==STAGE_TOUCH && t.elan==c.id) found=&t;
            if (!found) {
                found=allocate();
                if (!found) return false;
                found->elan=uint8_t(c.id);
                found->finger=finger();
            }
            if (c.palm) found->finger=FINGER_PALM;
            found->x13=axis(c.x,wq,Translator::maxX);
            found->y13=-axis(c.y,hq,Translator::maxY);
        }
        return true;
    }
    unsigned emit(uint64_t nowUs,uint8_t (&out)[capacity]) {
        unsigned n=prefix;
        bool active=button;
        for (auto &t:path) if (t.stage) {
            contact(out+n,&t,t.stage);
            n+=CONTACT_BYTES;
            if (t.stage==STAGE_OUT) t.stage=0;
            else if (t.stage==STAGE_BREAK) t.stage=STAGE_OUT;
            else {active=true; t.stage=STAGE_TOUCH;}
        }
        // The report carries 21 bits of host uptime in milliseconds. The
        // wire clock wraps naturally. Preserve real pauses between gestures.
        header(button,out,uint32_t((nowUs/1000u)%(1u<<21)),active);
        idlePending=false;
        if (n!=prefix && !busy()) idlePending=true;
        return n;
    }
};

// Choose a service at a neutral boundary only. A late match must never
// split a click between two devices or duplicate pointer motion.
struct Route {
    bool active, native;
    bool choose(bool engaged,bool attached) {
        if (!active) native=attached;
        active=engaged;
        return native;
    }
    void fallback(bool engaged) { active=engaged; native=false; }
};
} } // namespace Thena::MT
