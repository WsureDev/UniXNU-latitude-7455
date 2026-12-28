// SPDX-License-Identifier: MIT
#include "DellSensors.h"
#include "DellGeni.h"
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace Thena;

static void put16(uint8_t *p,unsigned v) { p[0]=uint8_t(v); p[1]=uint8_t(v>>8); }
static void desc(uint8_t *b,Port p) {
    put16(b,30); put16(b+2,256); put16(b+4,240); put16(b+6,0x21);
    put16(b+8,0x22); put16(b+10,p==Keys?11:31); put16(b+16,0x24);
    put16(b+20,p==Keys?0x6243:0x4f3); put16(b+22,p==Keys?0:0x32fb);
}
struct Sensors {
    unsigned condition=0;
    unsigned statusReads=0;
    bool read(unsigned addr,unsigned off,uint32_t &v) {
        if (condition==1) return false;
        // Only version, control and TRDY are reproduced from snapshot 388.
        // Status values below are synthetic: the previous image skipped them.
        const uint32_t ctrl[] = {0x9d60fff9,0x9d603ff9,0x9d603ff9,0x9d63fff9};
        if (addr>=srotBase(0) && addr<=srotBase(3)) {
            assert(off==0 || off==4);
            v=off ? ctrl[(addr-srotBase(0))/4096] : 0x20080000;
            if (off && condition==2) v&=~(1u<<21);
            if (off && condition==3) v&=~(1u<<4);
            if (!off && condition==11) v=0x10080000;
            if (off && condition==12) v|=2;
            if (off && condition==15) v|=(1u<<18);
            if (off && condition==17) v&=~1u;
            if (off && condition==22 && addr==srotBase(0)) v^=1u<<20;
            return true;
        }
        assert(addr>=tmBase(0) && addr<=tmBase(3));
        assert(off==0xe4 || (off>=0xa0 && off<=0xdc && off%4==0));
        if (off==0xe4) v=(condition==4 || condition==9 || condition==10 || condition>=18) ? 0:1;
        else {
            ++statusReads;
            if (condition>=18) {
                // Snapshot 390 supplied only bank maxima and one final hole.
                // These per-point words and subsequent recovery are synthetic.
                const uint32_t maxima[]={405,417,436,396};
                v=(1u<<21)|maxima[(addr-tmBase(0))/4096];
                if (addr==tmBase(1) && off==0xa8) {
                    if (condition==18) v=417; // valid bit clear
                    if (condition==20) v=(1u<<21)|650;
                    if (condition==21) return false;
                }
                return true;
            }
            assert(ctrl[(addr-tmBase(0))/4096] & (8u<<((off-0xa0)/4)));
            v=(1u<<21)|483u;
            if (condition==9) v=483; // stable value without VALID
            if (condition==10 && addr==tmBase(0) && off==0xa4) v=0;
            if (condition==13 && addr==tmBase(2) && off==0xa8) return false;
            if (condition==14 && addr==tmBase(0) && off==0xd0) v=0;
            if (condition==16 && addr==tmBase(3) && off==0xd8) v=(1u<<21)|1501;
            if (addr==tmBase(3) && off==0xb4) {
                if (condition==5) v=0;
                if (condition==6) v=(1u<<21)|0xfff;
                if (condition==7 || condition==10) v=(1u<<21)|650;
                if (condition==8) v=(1u<<21)|649;
            }
        }
        return true;
    }
};
static void sensors() {
    Thermal t={};
    assert(Thermal::decode(0xffe)==-2 && Thermal::decode(0x7ff)==2047);
    for (unsigned i=0; i<=17; ++i) {
        Sensors s{i}; t.sample(s); assert(t.safe()==(i==0 || i==4 || i==8));
        assert(t.retryable()==(i==5 || i==9 || i==14));
        if (i==0 || i==4) {
            assert(t.high==483 && t.ready==15 && s.statusReads==50);
            assert(t.trdy==(i==4 ? 0u:15u));
        }
        if (i==7) assert(t.high==650 && t.complete());
        if (i==8) assert(t.high==649);
        if (i==9) assert(!t.high && !t.ready && s.statusReads==50);
        if (i==10) assert(t.high==650 && t.missing(0)==2);
        if (i==13) assert(t.fault==4);
        if (i==14) assert(t.missing(0)==0x1000);
        if (i==2 || i==3 || i==11 || i==12 || i==15 || i==17)
            assert(!s.statusReads && t.rejected==15);
    }
    Sensors partial{18}, live{19};
    t.sample(partial);
    assert(t.reads==50 && !t.safe() && t.high==436 && t.valid[1]==0x7fb);
    assert(t.holes[0][1]==4 && t.missing(1)==4 && t.rounds==1 && !t.trdy);
    t.retry(partial);
    assert(t.retryable() && partial.statusReads==51 && t.holes[1][1]==4);
    t.retry(live);
    assert(t.safe() && t.reads==52 && live.statusReads==1 && t.holes[2][1]==0);
    t.retry(live);
    assert(t.rounds==3 && live.statusReads==1);
    t.sample(partial); // no valid bit from the preceding acquisition
    assert(!t.safe() && t.missing(1)==4 && t.reads==50 && t.rounds==1);
    t.retry(partial); t.retry(partial); t.retry(live);
    assert(!t.safe() && !t.retryable() && t.rounds==3 && t.reads==52);
    for (unsigned i=20; i<=22; ++i) {
        Sensors bad{i};
        t.sample(partial); t.retry(bad); t.retry(live);
        assert(!t.safe() && t.rounds==2 && !t.retryable());
        if (i==20) assert(t.high==650);
        if (i==21) assert(t.fault==2);
        if (i==22) assert(t.rejected==1);
    }
}

struct Model {
    unsigned problem=0, op=0, selected=0, n=0, pop=0, writes=0, sends=0, polls=0, clock=0;
    unsigned cancels=0, aborts=0;
    bool fed=false, configured=false;
    uint8_t data[inputMax]={};
    void delay(unsigned us) { assert(us<=50); assert(++polls<1500); }
    bool read(uint32_t a,unsigned r,uint32_t &v) {
        v=0;
        if (problem==1) return false;
        if (a>=tlmm) {
            if (r==0 && (a==pin(0)||a==pin(1))) v=problem==2?0:4;
            return true;
        }
        if (a==votes) {assert(r==0x20);v=8;return true;}
        if (a==functional || a==ahb) {if (problem==3) v=0x80000000;return true;}
        assert(a==engine);
        switch (r) {
            case 0x68: v=problem==4?0:0x300;break;
            case 0x40:
                if (problem==5 || (problem==15 && configured) ||
                    (sends && ((problem==13 && !cancels) || (problem==14 && !aborts) || problem==16))) v=1;
                break;
            case 0xe28:v=(problem==6?2:16)<<16;break;
            case 0x48: v=0x21;break;
            case 0x278:v=problem==7?1:0x503018;break;
            case 0x610:
                if (problem==8 || problem>=13) v=0;
                else if (problem==9) v=0x401;
                else if (op==1 && !fed) v=1u<<30;
                else v=1;
                break;
            case 0x804:
                if (op==2) v=problem==10 ? 0x1ffffff : (problem==11 ? 0 : (n+3)/4);
                break;
            case 0x780:
                for (unsigned i=0;i<4 && pop<n;++i) v|=uint32_t(data[pop++])<<(8*i);
                break;
        }
        return true;
    }
    bool write(unsigned a,unsigned r,uint32_t v) {
        assert(a==engine || (a==votes && r==0x20));
        if (a==votes) { clock=v; assert(v==(8|0x7c0)); return true; }
        ++writes;
        if (r==0x614) configured=true;
        if (r==0x604) {
            assert(sends && problem!=15);
            if (!cancels) { assert(v==4); ++cancels; }
            else { assert(v==2 && !aborts); ++aborts; }
        }
        if (r==0x270) n=v;
        if (r==0x600) {
            op=v>>27; selected=(v>>9)&0x7f;fed=false;
            assert(selected==5 || selected==0x2c);
            if (op==2) {pop=0; if (n==30) desc(data,selected==5?Keys:Pad);}
            ++sends;
        }
        if (r==0x700) {
            assert(op==1);
            assert(v==0x20 || v==0x08000024 || v==0x01000024);
            fed=true;
        }
        return problem!=12;
    }
};
static void transfer() {
    for (unsigned i=0; i<17; ++i) {
        Model m{i}; Bus<Model> bus={};
        bool ok=bus.open(m);
        if ((i>=1 && i<=7) || i==12) {
            assert(!ok && !m.sends);
            if (i<8) assert(!m.writes);
            continue;
        }
        assert(ok && m.clock==(8|0x7c0));
        Endpoint k={},p={};
        if (i!=0) {
            assert(!bus.identify(Keys,k) && bus.broken);
            if (i==13 || i==14 || i==16) {
                assert(m.cancels==1 && m.aborts==unsigned(i!=13) && bus.stage==Timeout);
            }
            if (i==15) assert(!m.cancels && !m.aborts && !m.sends && bus.stage==Busy);
            unsigned sends=m.sends;
            assert(!bus.identify(Pad,p) && sends==m.sends);
            continue;
        }
        assert(bus.identify(Keys,k) && k.size==11 && bus.identify(Pad,p) && p.size==31);
        assert(bus.powerOrReset(Keys,k,false) && bus.powerOrReset(Keys,k,true));
        uint8_t b[64]={};
        assert(bus.transfer(Pad,nullptr,0,b,p.size));
        assert(!bus.transfer(Pad,nullptr,0,b,65));
        assert(!bus.transfer(Ports,nullptr,0,b,31));
        assert(!bus.transfer(Keys,b,2,b,30));
        assert(!bus.transfer(Pad,b,4,nullptr,0));
        assert(m.sends==7);
    }
}

static void packets() {
    uint8_t id[30]={}; Endpoint e={}; desc(id,Keys);
    assert(e.accept(Keys,id,30) && !e.accept(Pad,id,30));
    assert(!e.size && !e.command);
    for (unsigned i=0; i<30; ++i) assert(!e.accept(Keys,id,i));
    id[10]=65; assert(!e.accept(Keys,id,30));
    id[10]=11; id[16]=0x20; assert(!e.accept(Keys,id,30));
    Translator t={}; Output o={};
    uint8_t k[11]={11,0,1,2,0,4,5};
    assert(t.convert(Keys,k,11,o)==Keyboard && o.count==8 && o.bytes[0]==2 && o.bytes[2]==4 && o.bytes[3]==5);
    memset(k+3,0,8); assert(t.convert(Keys,k,11,o)==Keyboard && !o.bytes[2]);
    k[6]=254; assert(t.convert(Keys,k,11,o)==Invalid && !o.count);
    uint8_t m[31]={11,0,1,3,0x81,0x7f};
    assert(t.convert(Pad,m,31,o)==Relative && o.count==3 && o.bytes[0]==3 && o.bytes[1]==129 && o.bytes[2]==127);
    m[0]=31;m[2]=84;m[3]=17;m[6]=0x13;
    put16(m+7,1400);put16(m+9,1300);
    assert(t.convert(Pad,m,31,o)==Precision && o.bytes[0]==1 && o.bytes[1]==0);
    put16(m+7,1403);put16(m+9,1298);
    assert(t.convert(Pad,m,31,o)==Precision && o.bytes[1]==3 && o.bytes[2]==254);
    m[6]=0x23; put16(m+7,3400);
    assert(t.convert(Pad,m,31,o)==Precision && !o.bytes[1]);
    m[3]=0; assert(t.convert(Pad,m,31,o)==Precision && !o.bytes[0] && !t.tracking);
    m[3]=16;m[6]=3;put16(m+7,3529);assert(t.convert(Pad,m,31,o)==Invalid);
    for (unsigned i=0;i<31;++i) assert(t.convert(Pad,m,i,o)==Invalid);
    m[0]=0; assert(t.convert(Pad,m,31,o)==ResetDone);
    m[0]=m[1]=255;assert(t.convert(Pad,m,31,o)==NoEvent);
    // Every possible prefix length, exact allocation per reported buffer.
    for (unsigned n=2; n<=64; ++n) {
        uint8_t *r=new uint8_t[n]();
        for (unsigned i=0; i<65536; ++i) {
            put16(r,i); if (n>2) r[2]=uint8_t(i%2 ? 84 : 1);
            auto frame=t.convert(Pad,r,n,o);
            if (i>n && i!=65535) assert(frame==Invalid && o.count==0);
        }
        delete[] r;
    }
}
int runThenaUnitTests() {
    sensors(); transfer(); packets();
    puts("PASS Thena sensor coverage, GENI bounds, HID descriptors and packets");
    return 0;
}
#ifndef THENA_DRIVER_FIXTURE
int main() { return runThenaUnitTests(); }
#endif
