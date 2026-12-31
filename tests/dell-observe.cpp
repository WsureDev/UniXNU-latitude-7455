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
    for (uint64_t ms : {0u,54835u,98361u,180000u,599999u,600000u,660000u}) {
        G g={};
        assert(g.poll(77,77)==G::WAITING);
        auto s=g.finish(77,77+ms*1000,true,true,true,2);
        assert(s==(ms<600000?G::READY_PERSISTENT:G::TIMED_OUT));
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
    for (unsigned mask=0;mask<64;mask++) {
        G g={};
        const bool service=mask&1,lba=mask&2,id=mask&4;
        const unsigned mode=mask>>3;
        const auto s=g.finish(1,1,service,lba,id,mode,true);
        assert(s==(mask==((4u<<3)|7u) ? G::READY_PERSISTENT : G::FAILED));
    }
    G g={};
    assert(g.poll(8,600000008)==G::TIMED_OUT);
    assert(g.finish(8,10,true,true,true,2)==G::TIMED_OUT);
    static_assert(Thermal::windowUs==5000 && Thermal::maxRounds==3);
    static_assert(limitDC==800 && emergencyDC==850);
    for (unsigned t : {650u,799u,800u,850u}) {
        Thermal v={}; v.ready=15; v.high=t; assert(v.safe()==(t<800));
    }
}

struct Hardware {
    std::map<unsigned,unsigned> regs;
    unsigned maps=0,reads=0,se=0,writes=0,mode=0,rx=0;
    std::vector<unsigned> tx,acks,controls;
    unsigned drained=0,commands=0,txLen=0;
    bool voteReject=false;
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
        regs[ecEngine+0x260]=regs[ecEngine+0x284]=n==4?0x7f8fe:(n==1?0xff:0);
        regs[ecEngine+0x264]=regs[ecEngine+0x288]=n==4?0xffefe:0;
    }
    bool add(uint32_t base,bool writable=false) {
        ++maps;
        assert(writable==(base==ecEngine || base==votes));
        assert(base!=engine);
        return true;
    }
    bool read(unsigned base,unsigned off,unsigned &dst) {
        ++reads;
        assert(base!=engine);
        if(base==ecEngine) ++se;
        if(mode==5) return false;
        dst=regs[base+off];
        if(base==ecEngine && off==0x780) {
            // 0x0e1002 in 4x8 FIFO -> rx[0]=0x02, rx[1]=0x10, rx[2]=0x0e -> raw=0x02100e -> word=0x0e10=3600
            dst=mode==7?0:(mode==8?0xffffff:(mode==6?(rx==0?0x02u:(rx==1?0x10u:0x0eu)):0x0e1002u));
            ++rx;
            assert(regs[ecEngine+0x804]&0x1ffffff);
            ++drained;
            --regs[ecEngine+0x804];
        }
        return true;
    }
    bool write(unsigned base,unsigned off,unsigned v) {
        assert(base==ecEngine || (base==votes && off==0x20));
        ++writes;
        if(base==votes) {
            assert((v&0x83c0u)==0x83c0u);
            if(!voteReject) regs[base+off]=v;
            return true;
        }
        if(off==0x48 || off==0x278 || off==0xe1c || off==0x260 || off==0x264 || off==0x284 || off==0x288) {
            regs[base+off]=v;
            return true;
        }
        if(off==0x600) {
            bool read=(v>>27)==2;
            bool stretch=(v&4u)!=0;
            assert(v==((read?2u:1u)<<27 | (0x3bu<<9) | (stretch?4u:0u)));
            if(read) assert(!stretch);
            else assert(stretch==(txLen==3));
            ++commands;
            regs[base+off]=v;
            if (read) assert(commands>=2 && !(regs[base+0x610]&~EcBus<Hardware>::rxBenign));
            if (mode==10 && read) assert(regs[base+0x40]==0x1000);
            regs[base+0x40]=!read && stretch && mode==10?0x1000:0;
            const unsigned kept=mode==21 ? (regs[base+0x610]&0x08000080u) : 0u;
            regs[base+0x610]=kept|(mode==1?0x409:mode==2?0:mode==3?0x2001:read?0x08000081:0x40000041);
            if(read) regs[base+0x804]=mode==4?0xa0000001:mode==6?0x90000003:mode==21?0x80000001:0xb0000001;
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
            assert(v && !(v&~regs[base+0x610]) && !(v&~EcBus<Hardware>::clearable));
            acks.push_back(v);
            const unsigned keep=(mode==21 ? 0x08000080u : 0u);
            regs[base+0x610]=(regs[base+0x610]&~v)|(regs[base+0x610]&keep);
            if(mode==9) regs[base+0x800]=1;
        } else if(off==0x700) {
            tx.push_back(v);
        } else if(off==0x26c) {
            assert(v==3 || v==6);
            txLen=v;
        } else {
            assert(off==0x270 && v==3);
        }
        return true;
    }
    void delay(unsigned t) { assert(t==10 || t==50 || t==100 || t==1000); }
};

int main() {
    gateTests();
    for (auto v : std::map<unsigned,unsigned>{{pin(20),0},{votes+0x20,~0u},{functional+0x62c,1u<<31},
          {functional+0x63c,2},{ahb,1u<<31},{ecEngine+0x68,0},{ecEngine+0x48,0x21},
          {ecEngine+0x278,0},{ecEngine+0x258,1},{ecEngine+0x260,1},{ecEngine+0x254,1},
          {ecEngine+0x610,1},{ecEngine+0x40,1},{ecEngine+0x800,1},
          {ecEngine+0xe24,1},{ecEngine+0xe28,1},{ecEngine+0x7c,1}}) {
        Hardware h; h.regs[v.first]=v.second; EcBus<Hardware> bus={};
        assert(bus.open(h)!=EcResult::Sample);
        if(v.first<ecEngine || v.first==pin(20)) assert(h.se==0);
    }
    {
        // Proactive SE5 initialization when UEFI leaves vote/timing/packing at reset defaults.
        Hardware h;
        h.regs[votes+0x20]=0x8102a810; // missing 0x3c0 QUP0 AHB/Core votes (Snapshot 1394)
        h.regs[ecEngine+0x48]=0;
        h.regs[ecEngine+0x278]=0;
        h.regs[ecEngine+0xe1c]=0x14;   // bit 2 wrapper IRQ enabled
        h.packing(0);                  // unconfigured packing
        EcBus<Hardware> b={};
        assert(b.open(h)==EcResult::Sample);
        assert(b.added==0x3c0u && (b.vote&0x83c0u)==0x83c0u);
        assert(b.clk==0x71u && b.scl==0xa02c1au && b.wrapper==0x10u && b.width==4u);
        // Active STMP(0x01..0x07) + boardTempDC curve + RFAN(0) cycle.
        static_assert(EcBus<Hardware>::boardTempDC(200)==250);
        static_assert(EcBus<Hardware>::boardTempDC(450)==370);
        static_assert(EcBus<Hardware>::boardTempDC(540)==520);
        static_assert(EcBus<Hardware>::boardTempDC(600)==620);
        static_assert(EcBus<Hardware>::boardTempDC(684)==662);
        static_assert(EcBus<Hardware>::boardTempDC(850)==720);
        assert(b.sendTempChannel(0,684)==EcResult::Invalid && b.sendTempChannel(8,684)==EcResult::Invalid);
        assert(b.sendTemp(684)==EcResult::Sample);
        assert(h.tx.size()==2 && h.tx[0]==0x020120fbu && h.tx[1]==684u);
        for (unsigned ch=2; ch<=7; ++ch) {
            b.rearm();
            assert(b.sendTempChannel(ch,662)==EcResult::Sample);
            assert(h.tx[h.tx.size()-2]==(0x020020fbu|(ch<<16)) && h.tx.back()==662u);
        }
        b.rearm();
        unsigned data=0;
        assert(b.query(data)==EcResult::Sample && data==0x02100eu);
        EcReport rep={}; rep.mode=unsigned(EcMode::Active);
        rep.recordTemp(EcResult::Sample,684,100);
        rep.record(EcResult::Sample,data,200);
        assert(rep.stmpOk==1 && rep.socDC==684 && rep.ok==1 && rep.valid==1 && rep.rpm==3600 && rep.peak==3600);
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
            assert(data==0x02100eu && h.drained==1 && h.acks.back()==0x08000081);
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
    for(unsigned mode=10;mode<=21;++mode) {
        Hardware h; h.mode=mode; EcBus<Hardware> b={};
        unsigned data=0;assert(b.open(h)==EcResult::Sample);
        auto result=b.query(data);
        if(mode==10) {
            assert(result==EcResult::Sample && data==0x02100eu && h.commands==2);
            assert(h.acks.back()==0x08000081 && !h.regs[ecEngine+0x610]);
        } else if(mode==19) {
            assert(result==EcResult::Sample && data==0x02100eu && h.commands==2);
            assert(h.acks.back()==0x80000081u && !h.regs[ecEngine+0x610]);
        } else if(mode==21) {
            assert(result==EcResult::Sample && data==0x02100eu && h.commands==2);
            assert((h.regs[ecEngine+0x610]&~EcBus<Hardware>::rxBenign)==0);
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
    }
    // Exact Snapshot 1597 real-silicon SE5 register profile across multi-second STMP+RFAN cycles,
    // including sticky rxBenign (0x08000080) after 0x618 clear and RX_LAST tail=0 (0x80000001).
    {
        Hardware h;
        h.mode=21;
        h.regs[pin(20)]=h.regs[pin(21)]=7;
        h.regs[votes+0x20]=0x8102afd0u;
        h.regs[functional+0x62c]=0x4000u;
        h.regs[functional+0x63c]=0x100001u;
        h.regs[ecEngine+0x68]=0x303u;
        h.regs[ecEngine+0x48]=0x71u;
        h.regs[ecEngine+0x278]=0xa02c1au;
        h.regs[ecEngine+0x610]=0u;
        h.regs[ecEngine+0x614]=0x33c0007eu;
        h.regs[ecEngine+0xe1c]=0u;
        h.regs[ecEngine+0xe24]=16u<<16;
        h.regs[ecEngine+0xe28]=32u<<16;
        h.packing(4);
        EcBus<Hardware> b={};
        EcReport rep={}; rep.mode=unsigned(EcMode::Active);
        for (unsigned temp : {459u, 666u, 725u}) {
            assert(b.open(h)==EcResult::Sample && !b.added);
            assert(b.sendTemp(temp)==EcResult::Sample);
            rep.recordTemp(EcResult::Sample,temp,temp*1000);
            b.rearm();
            unsigned data=0;
            assert(b.query(data)==EcResult::Sample && data==0x02100eu);
            rep.record(EcResult::Sample,data,temp*1000+500);
        }
        assert(rep.stmpOk==3 && rep.socDC==725 && rep.ok==3 && !rep.broken && rep.rpm==3600);
    }
    for (unsigned mode=0;mode<10;++mode) {
        Hardware h; h.mode=mode;
        if(mode==6) h.packing(1);
        EcBus<Hardware> b={}; EcReport v={}; v.mode=unsigned(EcMode::ObserveOnly);
        EcSnapshot snap={};
        unsigned bytes=0;
        auto res=b.open(h);
        if(res==EcResult::Sample) res=b.query(bytes);
        else v.recordOpenFailure(res);
        if(res!=EcResult::Fatal || mode!=5) {
            if(mode!=5) v.record(res,bytes,1);
        }
        if(mode==0 || mode==6 || mode==7 || mode==8) {
            assert(res==EcResult::Sample && v.fresh(2000001) && !v.fresh(2000002));
            if (mode==7) assert(bytes==0 && v.valid==1 && v.rpm==0);
            else if (mode==8) assert(bytes==0xffffffu && v.valid==0 && v.rpm==0 && !v.broken);
            else assert(bytes==0x02100eu && v.valid==1 && v.rpm==3600 && v.peak==3600);
            if (mode==6) assert((h.tx==std::vector<unsigned>{251,34,0}));
            else assert((h.tx==std::vector<unsigned>{0x22fb}));
            v.record(EcResult::Invalid,bytes,2); assert(!v.received && !v.raw && !v.valid && !v.rpm && !v.broken);
        } else if(mode==1 || mode==4) {
            assert(res==EcResult::Invalid && !v.broken);
            for (unsigned retry=2; retry<=4; ++retry) {
                v.record(res,bytes,retry); assert(!v.broken);
            }
            v.record(res,bytes,5); assert(v.broken && v.err==5);
        } else assert(res==EcResult::Fatal && v.broken);
        snap.publish(v); EcReport saved={};
        assert(snap.copy(saved) && saved.broken==v.broken && saved.peak==v.peak);
    }
    // In Active mode, 5 RFAN NACKs disable RFAN only while keeping STMP alive.
    {
        EcReport v={}; v.mode=unsigned(EcMode::Active);
        v.recordTemp(EcResult::Sample,660,100);
        for (unsigned k=0;k<5;++k) v.record(EcResult::Invalid,0,101+k);
        assert(v.rfanDisabled==1 && !v.stmpDisabled && !v.broken && v.stmpOk==1 && v.socDC==660);
    }
    puts("PASS gate, 80C/85C thermal, proactive SE5 init, STMP(0x01) feed and RFAN(0) RPM/faults");
}
