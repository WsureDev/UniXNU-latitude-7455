// SPDX-License-Identifier: MIT
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <map>
#include <vector>
#include "YogaDataGate.h"
#include "DellSensors.h"
#include "DellEc.h"
using namespace Thena;
static void gateTests() {
    using G=YogaDataGate;
    for (uint64_t ms : {0u,56500u,119000u,119999u,120000u,180000u}) {
        G g={};
        assert(g.poll(77,77)==G::WAITING);
        auto s=g.finish(77,77+ms*1000,true,true,true,2);
        assert(s==(ms<120000?G::READY_PERSISTENT:G::TIMED_OUT));
        assert(g.finish(77,555555555,true,false,false,1)==s);
        assert(!g.complete());
        if (G::ready(s)) { g.published(); assert(g.complete()); }
    }
    for (unsigned mask=0;mask<32;mask++) {
        G g={};
        const bool service=mask&1,lba=mask&2,id=mask&4;
        const unsigned mode=mask>>3;
        const auto s=g.finish(1,1,service,lba,id,mode);
        assert(s==(mask==23 ? G::READY_PERSISTENT : mask==9 ? G::READY_VOLATILE : G::FAILED));
    }
    G g={};
    assert(g.poll(8,120000008)==G::TIMED_OUT);
    assert(g.finish(8,10,true,true,true,2)==G::TIMED_OUT);
    static_assert(Thermal::windowUs==5000 && Thermal::maxRounds==3);
    for (unsigned t : {649u,650u,651u}) {
        Thermal v={}; v.ready=15; v.high=t; assert(v.safe()==(t==649));
    }
}

struct Hardware {
    std::map<unsigned,unsigned> regs;
    unsigned maps=0,reads=0,se=0,writes=0,mode=0,rx=0;
    std::vector<unsigned> tx,acks,controls;
    unsigned drained=0,commands=0;
    Hardware() {
        regs[pin(20)]=regs[pin(21)]=4;
        regs[votes+0x20]=0x83c0;
        regs[ecEngine+0x68]=3<<8;
        regs[ecEngine+0xe24]=regs[ecEngine+0xe28]=16<<16;
        regs[ecEngine+0x48]=0x81;
        regs[ecEngine+0x278]=(7<<20)|(12<<10)|24;
        regs[ecEngine+0x614]=0x33007e3f;
        packing(4);
    }
    void packing(unsigned n) {
        regs[ecEngine+0x260]=regs[ecEngine+0x284]=n==4?0x7f8fe:0xff;
        regs[ecEngine+0x264]=regs[ecEngine+0x288]=n==4?0xffefe:0;
    }
    bool add(uint32_t base,bool writable=false) {
        ++maps; assert(writable==(base==ecEngine)); assert(base!=engine); return true;
    }
    bool read(unsigned base,unsigned off,unsigned &dst) {
        ++reads;
        assert(base!=engine);
        if(base==ecEngine) ++se;
        if(mode==5) return false;
        dst=regs[base+off];
        if(base==ecEngine && off==0x780) {
            dst=mode==7?0:(mode==8?0xffffff:(mode==6?(1u+rx++):0x030201));
            assert(regs[ecEngine+0x804]&0x1ffffff);
            ++drained;
            --regs[ecEngine+0x804];
        }
        return true;
    }
    bool write(unsigned base,unsigned off,unsigned v) {
        assert(base==ecEngine); ++writes;
        if(off==0x600) {
            bool read=(v>>27)==2;
            assert(v==((read?2u:1u)<<27 | (0x3bu<<9) | (read?0u:4u)));
            ++commands;
            regs[base+off]=v;
            if (read) assert(commands==2 && !regs[base+0x610]);
            if (mode==10 && read) assert(regs[base+0x40]==0x1000);
            regs[base+0x40]=!read && mode==10?0x1000:0;
            regs[base+0x610]=mode==1?0x409:mode==2?0:mode==3?0x2001:read?0x08000081:0x40000041;
            if(read) regs[base+0x804]=mode==4?0xa0000001:mode==6?0x90000003:0xb0000001;
            if((!read && (mode==11 || mode==13 || mode==15 || mode==17)) ||
               (read && (mode==12 || mode==16 || mode==18))) {
                regs[base+0x40]=1;
                regs[base+0x610]=mode==16 || mode==17 ? 0x1008 : 0;
                if(mode==15) regs[base+off]^=0x200; // different target
            }
            if(mode==14 && read) regs[base+0x40]=0x1000;
            if(mode==19 && read) regs[base+0x610]=0x80000081;
            if(mode==20 && read) regs[base+0x610]=0x08000489;
        } else if(off==0x604) {
            assert((v==4 || v==2) && (regs[base+0x40]&1));
            controls.push_back(v);
            if(mode!=18 && !(mode==13 && v==4)) {
                regs[base+0x40]=0;
                regs[base+0x610]|=v==4?0x10:0x20;
            }
        } else if(off==0x618) {
            assert(v && !(v&~regs[base+0x610]) && !(v&0x80000000));
            acks.push_back(v);
            regs[base+0x610]&=~v;
            if(mode==9) regs[base+0x800]=1;
        } else if(off==0x700) tx.push_back(v);
        else { assert((off==0x26c || off==0x270) && v==3); }
        return true;
    }
    void delay(unsigned t) { assert(t==10); }
};
int main() {
    gateTests();
    for (auto v : std::map<unsigned,unsigned>{{pin(20),0},{votes+0x20,0},{functional+0x62c,1u<<31},
          {functional+0x63c,2},{ahb,1u<<31},{ecEngine+0x68,0},{ecEngine+0x48,0x21},
          {ecEngine+0x278,0},{ecEngine+0x258,1},{ecEngine+0x260,0},{ecEngine+0x254,1},
          {ecEngine+0x610,1},{ecEngine+0x40,1},{ecEngine+0x800,1},
          {ecEngine+0xe24,1},{ecEngine+0xe28,1},{ecEngine+0x7c,1}}) {
        Hardware h; h.regs[v.first]=v.second; EcBus<Hardware> bus={};
        assert(bus.open(h)!=EcResult::Sample && !h.writes);
        if(v.first<ecEngine || v.first==pin(20)) assert(h.se==0);
    }
    for (auto t : std::map<unsigned,unsigned>{{0x71,0xa02c1a},{0x81,0x702818},{0x21,0x702818},
             {0x11,0x302412},{0x80,0x702818},{0x83,0x702818},{0x41,0x301430}}) {
        Hardware h; EcBus<Hardware> b={};
        h.regs[ecEngine+0x48]=t.first; h.regs[ecEngine+0x278]=t.second;
        h.regs[ecEngine+0x614]=0; h.regs[ecEngine+0xe1c]=0x10;
        h.regs[votes+0x20]=0x8102afd0;
        const bool expected=t.first==0x71 || t.first==0x81;
        assert((b.open(h)==EcResult::Sample)==expected && !h.writes);
        if(expected) {
            unsigned data=0;
            assert(!b.mask && b.wrapper==0x10 && b.query(data)==EcResult::Sample);
            assert(data==0x010203 && h.drained==1 && h.acks.back()==0x08000081);
        }
    }
    assert(EcBus<Hardware>::timing(0x71,0xa0301a));
    for(unsigned n : {0u,15u,16u,32u,64u,65u,144u}) {
        Hardware h; EcBus<Hardware> b={};h.regs[ecEngine+0xe24]=n<<16;
        assert((b.open(h)==EcResult::Sample)==(n>=16 && n<=64));
    }
    for (unsigned mask : {1u,0x1000u,0x1001u}) {
        Hardware h; EcBus<Hardware> b={}; unsigned data=42;
        assert(b.open(h)==EcResult::Sample); h.regs[ecEngine+0x40]=mask;
        assert(b.query(data)==EcResult::Occupied && !h.writes && !data);
        assert(b.query(data)==EcResult::Fatal && !h.writes);
    }
    for(unsigned mode=10;mode<=20;++mode) {
        Hardware h; h.mode=mode; EcBus<Hardware> b={};
        unsigned data=0;assert(b.open(h)==EcResult::Sample);
        auto result=b.query(data);
        if(mode==10) {
            assert(result==EcResult::Sample && data==0x010203 && h.commands==2);
            assert(h.acks.back()==0x08000081 && !h.regs[ecEngine+0x610]);
        } else if(mode==20) {
            assert(result==EcResult::Invalid && !data && h.drained==1);
        } else {
            assert(result==EcResult::Fatal && data==0);
        }
        if(mode==11 || mode==12 || mode==16 || mode==17) {
            assert((h.controls==std::vector<unsigned>{4}));
            assert(!h.regs[ecEngine+0x40] && !h.regs[ecEngine+0x610]);
            if(mode==12 || mode==16) assert(h.drained==1);
        } else if(mode==13 || mode==18) {
            assert((h.controls==std::vector<unsigned>{4,2}));
            assert((h.regs[ecEngine+0x40]!=0)==(mode==18));
        } else assert(h.controls.empty());
        if(mode==19) assert(h.regs[ecEngine+0x610]==0x80000000);
    }
    for (unsigned mode=0;mode<10;++mode) {
        Hardware h; h.mode=mode;
        if(mode==6) h.packing(1);
        EcBus<Hardware> b={}; EcReport v={}; EcSnapshot snap={};
        unsigned bytes=0;
        auto res=b.open(h);
        if(res==EcResult::Sample) res=b.query(bytes);
        v.record(res,bytes,1);
        if(mode==0 || mode==6 || mode==7) {
            assert(res==EcResult::Sample && v.fresh(2000001) && !v.fresh(2000002));
            assert(bytes==(mode==7?0u:0x010203u));
            if (mode==6) assert((h.tx==std::vector<unsigned>{251,34,0}));
            else assert((h.tx==std::vector<unsigned>{0x22fb}));
            v.record(EcResult::Invalid,bytes,2); assert(!v.received && !v.raw && !v.broken);
        } else if(mode==1 || mode==4 || mode==8) {
            assert(res==EcResult::Invalid && !v.broken);
            v.record(res,bytes,2); assert(!v.broken);
            v.record(res,bytes,3); assert(v.broken && v.err==3);
        } else assert(res==EcResult::Fatal && v.broken);
        snap.publish(v); EcReport saved={};
        assert(snap.copy(saved) && saved.raw==0 && saved.broken==v.broken);
    }
    puts("PASS gate, deadlines, thermal, inherited SE5 and RFAN faults");
}
