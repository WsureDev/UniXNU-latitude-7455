// SPDX-License-Identifier: MIT
// Synthetic HID data only. No kernel hardware interfaces.
#include "DellMultitouch.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <set>
using namespace Thena;
using namespace Thena::MT;

static void features() {
    uint8_t b[MAX_FEATURE]={},single[MAX_FEATURE]={};
    const unsigned full=feature(0xdb,0,b,sizeof b);
    assert(full==sizeof b && full==74 && b[0]==0xdb && b[1]==1);
    unsigned k=2;
    for (auto id:kInitReports) {
        unsigned n=get16(b+k);
        assert(k+2+n<=full && b[k+2]==id && n==feature(id,0,single,sizeof single));
        assert(memcmp(b+k+2,single,n)==0);
        assert(!feature(id,0,single,n-1));
        k+=2+n;
    }
    assert(k==full);
    assert(feature(1,0xdb,b,sizeof b)==5 && get16(b+3)==full-1);
    assert(feature(0xd9,0,b,sizeof b)==17);
    assert(get16(b+1)==Translator::physicalX && get16(b+5)==Translator::physicalY);
    assert(int16_t(get16(b+9))==-2*wq && int16_t(get16(b+13))==2*wq);
    assert(!feature(0xdb,0,b,full-1) && !feature(0xff,0,b,sizeof b));
    assert(!feature(1,0,b,sizeof b) && !feature(0xd9,0,nullptr,0));
}

struct Packet {
    uint8_t b[inputBytes(Pad)]={inputBytes(Pad),0,0x54};
    void add(unsigned slot,unsigned id,unsigned x,unsigned y,unsigned flags=tip|confidence) {
        b[3]+=1u<<4;
        uint8_t *c=b+lengthBytes+ptpHeader+ptpStride*slot;
        c[0]=uint8_t(id<<4)|flags;
        put16(c+1,x); put16(c+3,y);
    }
};
static unsigned timestamp(const uint8_t *b) {
    return (b[9]>>3)|(unsigned(b[10])<<5)|(unsigned(b[11])<<13);
}
static void frames() {
    Contacts f={};
    Packet p;
    p.add(4,15,0,0);
    assert(f.parse(p.b,sizeof p.b) && f.count==1 && f.point[0].id==15);
    Encoder e={};
    uint8_t b[capacity]={};
    assert(e.update(f) && e.emit(0,b)==prefix+CONTACT_BYTES);
    auto *c=b+prefix;
    assert(b[0]==2 && b[7]==3 && b[8]==0x31 && (c[3]>>5)==STAGE_MAKE);
    assert((get16(c)&0x1fff)==(unsigned(-wq)&0x1fff));
    assert(((unsigned(c[1]>>5)|(unsigned(c[2])<<3)|((c[3]&3)<<11)))==hq);
    auto id=c[8]&15;
    p={};
    p.b[3]=1;
    p.add(0,15,Translator::maxX,Translator::maxY);
    assert(f.parse(p.b,sizeof p.b) && e.update(f));
    // No software pause cap or distance threshold. Wire time wraps at 21 bits.
    assert(e.emit(72000000,b)==prefix+CONTACT_BYTES && timestamp(b)==72000);
    assert((b[9]&FLAG_BUTTON) && (c[3]>>5)==STAGE_TOUCH && (c[8]&15)==id);
    assert((get16(c)&0x1fff)==wq);
    p.b[6]=uint8_t((15<<4)|tip);
    assert(f.parse(p.b,sizeof p.b) && e.update(f));
    assert(e.emit((uint64_t(1)<<21)*1000,b)==prefix+CONTACT_BYTES && !timestamp(b));
    assert(((c[3]>>2)&7)==FINGER_PALM);
    p.b[6]|=confidence;
    assert(f.parse(p.b,sizeof p.b) && e.update(f));
    e.emit(0,b);
    assert(((c[3]>>2)&7)==FINGER_PALM);
    assert(e.update({}) && e.emit(0,b)==prefix+CONTACT_BYTES && (c[3]>>5)==STAGE_BREAK);
    assert(b[7]==2 && !(b[9]&FLAG_BUTTON) && e.needsTail());
    assert(e.emit(0,b)==prefix+CONTACT_BYTES && (c[3]>>5)==STAGE_OUT);
    assert(e.needsTail() && e.emit(0,b)==prefix && !e.busy());
    p={};
    assert(!f.parse(nullptr,0) && !f.parse(p.b,sizeof p.b-1));
    p.add(1,1,Translator::maxX+1,0);
    assert(!f.parse(p.b,sizeof p.b));
    p={}; p.add(1,4,1,1); p.add(3,4,1,1);
    assert(!f.parse(p.b,sizeof p.b));
    p={}; p.add(2,1,1,1); p.b[3]=0;
    assert(!f.parse(p.b,sizeof p.b));
    // Exhaust all overlapping generations with five new contacts each time.
    for (unsigned generation=0;generation<=tracks;++generation) {
        p={};
        for (unsigned i=0;i<slots;++i)
            p.add(i,(slots*generation+i)%tracks,i,i);
        assert(f.parse(p.b,sizeof p.b) && e.update(f));
        unsigned n=e.emit(generation*1000,b);
        if (generation>=2) assert(n==capacity);
        std::set<unsigned> ids;
        for (unsigned j=prefix;j<n;j+=CONTACT_BYTES) {
            const unsigned wire=b[j+8]&15;
            assert(wire && ids.insert(wire).second);
        }
    }
}

// Use the actual driver's handoff and submission state machine. Replace
// only the registry walk and the IOHID transport with deterministic fakes.
namespace mt=Thena::MT;
static unsigned stacks,walks,sent;
static bool failNext;
struct Fake {
    bool submitMT(const uint8_t *b,unsigned n) {
        assert(n>=prefix && n<=capacity && b[0]==2 && b[8]==0x31);
        assert(!b[1] && !(b[9]&(FLAG_BUTTON|FLAG_HOST_CLICK)));
        ++sent;
        if (failNext) {failNext=false;return false;}
        return true;
    }
};
static Fake fake,*bridge;
static unsigned attachedStack(Fake *) {++walks;return stacks;}
#include "ThenaMTFixture.inc"
static void routing() {
    Packet p;
    p.add(0,5,280,100);p.b[3]|=1;
    auto offer=[&](){ return dell_mt_report(Precision,p.b,sizeof p.b,0); };
    assert(!offer() && !walks);
    bridge=&fake;
    stacks=Interface|Driver;
    assert(!offer() && sent==1 && !stats.native);
    stacks|=Device|Client;
    assert(!offer() && walks==1); // no split click
    p={}; assert(!offer());
    p.add(2,5,300,100);
    assert(offer() && stats.native==1);
    p={}; assert(offer());
    assert(encoder.needsTail());
    assert(!dell_mt_report(NoEvent,nullptr,0,1));
    assert(!dell_mt_report(NoEvent,nullptr,0,2) && !encoder.busy());
    assert(stats.tails==2);
    stacks=0; p.add(4,3,700,500);
    assert(!offer()); // lost client
    p={};assert(!offer());
    stacks=Interface|Driver|Device|Client;
    p.add(1,4,0,0);
    failNext=true;
    assert(!offer() && stats.errors==1 && !encoder.busy());
    assert(!offer()); // rejected stroke stays on pointer
    p={};assert(!offer());
    p.add(1,4,0,0);
    assert(offer() && encoder.busy());
    assert(!dell_mt_report(Invalid,nullptr,0,3) && !encoder.busy());
    p={};p.b[3]=1;
    assert(offer() && route.active && !encoder.button);
    stacks=0;
    p.add(0,0,100,200);
    assert(offer() && route.active && !encoder.button);
    p={};assert(offer() && !route.active);
    p.b[3]=1;assert(!offer()); // a new click may change owners
    p={};assert(!offer());
    stacks=Interface|Driver|Device|Client;
    p.b[3]=1;failNext=true;
    assert(!offer() && route.active && !route.native);
    assert(!offer() && route.active); // no re-probe during a failed button-only press
    p={};assert(!offer() && !route.active);
    puts("PASS MT2 contact path excludes every physical press and keeps button-only ownership");
}
int main() {
    features(); frames(); routing();
    puts("PASS ELAN MT2 features, contact lifecycle, ownership, reject and fallback");
}
